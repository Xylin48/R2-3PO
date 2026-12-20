#!/usr/bin/env python3
"""Isolated state-machine smoke test for the virtual Game Boy console."""
from __future__ import annotations

import importlib.util
import json
import os
import subprocess
import sqlite3
import sys
import tempfile
import time
from pathlib import Path
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
CONSOLE = REPO / "GameBoyAdvance.py"

# A controller key must be released even if the keydown command reports failure.
source = CONSOLE.read_text(encoding="utf-8")
press_start = source.index("def press_button(")
press_end = source.index("\n\ndef print_result", press_start)
press_source = source[press_start:press_end]
finally_start = press_source.find("    finally:")
assert finally_start >= 0, "button handling must release held input in a finally block"
finally_source = press_source[finally_start:]
assert '["xdotool", "keyup", "--window", pressed_window, key]' in finally_source
assert "input_error = f\"Button input failed: {exc}\"" in press_source



def run(root: Path, emulator: Path, *args: str, expect_ok: bool = True) -> dict:
    env = os.environ.copy()
    env["R2_GAMEBOY_ROOT"] = str(root)
    env["R2_MGBA_EXECUTABLE"] = str(emulator)
    proc = subprocess.run(
        [sys.executable, str(CONSOLE), "--json", *args],
        text=True, capture_output=True, env=env, timeout=10,
    )
    if not proc.stdout.strip():
        raise AssertionError(f"No JSON output for {args}: {proc.stderr}")
    result = json.loads(proc.stdout)
    if expect_ok and proc.returncode != 0:
        raise AssertionError(f"{args} failed: {result} {proc.stderr}")
    if not expect_ok and proc.returncode == 0:
        raise AssertionError(f"{args} unexpectedly succeeded: {result}")
    return result


def reject_event_and_run(root: Path, emulator: Path, event_type: str,
                         *args: str) -> None:
    """Inject a failed event insert and assert no device change survives it."""
    assert event_type.isidentifier()
    state_path = root / "State" / "console_state.db"
    with sqlite3.connect(state_path) as state_db:
        state_db.execute(
            "CREATE TRIGGER reject_event BEFORE INSERT ON console_events "
            f"WHEN NEW.event_type='{event_type}' BEGIN SELECT RAISE(IGNORE); END"
        )
    try:
        env = os.environ.copy()
        env["R2_GAMEBOY_ROOT"] = str(root)
        env["R2_MGBA_EXECUTABLE"] = str(emulator)
        rejected = subprocess.run(
            [sys.executable, str(CONSOLE), "--json", *args],
            text=True, capture_output=True, env=env, timeout=10,
        )
        assert rejected.returncode != 0, (event_type, rejected.stdout)
        assert f"Console event {event_type} was not recorded" in rejected.stderr, (
            event_type, rejected.stdout, rejected.stderr
        )
    finally:
        with sqlite3.connect(state_path) as state_db:
            state_db.execute("DROP TRIGGER reject_event")


def reject_rewritten_state(root: Path, emulator: Path, database: Path,
                           trigger: str, *args: str) -> None:
    with sqlite3.connect(database) as db:
        db.execute(trigger)
    try:
        env = os.environ.copy()
        env["R2_GAMEBOY_ROOT"] = str(root)
        env["R2_MGBA_EXECUTABLE"] = str(emulator)
        result = subprocess.run(
            [sys.executable, str(CONSOLE), "--json", *args],
            text=True, capture_output=True, env=env, timeout=10,
        )
        assert result.returncode != 0, (args, result.stdout)
        assert "transition was not recorded exactly" in result.stdout + result.stderr, (
            args, result.stdout, result.stderr
        )
    finally:
        with sqlite3.connect(database) as db:
            db.execute("DROP TRIGGER rewrite_state")



def main() -> int:
    with tempfile.TemporaryDirectory(prefix="r2-gameboy-test-") as temp:
        root = Path(temp) / "device"
        cartridges = root / "Cartridges"
        cartridges.mkdir(parents=True)
        emulator = Path(temp) / "fake-mgba"
        launch_args = Path(temp) / "mgba-arguments.json"
        launch_pid = Path(temp) / "mgba-pid"
        emulator.write_text(
            "#!/usr/bin/env python3\n"
            "import json, os, sys, time\n"
            "from pathlib import Path\n"
            "Path(" + repr(str(launch_args)) + ").write_text(json.dumps(sys.argv[1:]))\n"
            "Path(" + repr(str(launch_pid)) + ").write_text(str(os.getpid()))\n"
            "time.sleep(60)\n",
            encoding="utf-8",
        )
        emulator.chmod(0o755)

        # Powering on empty turns on the device but must not launch an emulator.
        result = run(root, emulator, "power", "on")
        assert result["power_state"] == "on"
        assert result["cartridge_inserted"] is False
        assert result["emulator_pid"] is None
        assert result["power_changed"] is True
        stopped = run(root, emulator, "power", "off")
        assert stopped["power_state"] == "off" and stopped["power_changed"] is True
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            off_count = state_db.execute(
                "SELECT COUNT(*) FROM console_events WHERE event_type='console_powered_off'"
            ).fetchone()[0]
            repeated = run(root, emulator, "power", "off")
            assert repeated["ok"] is True and repeated["power_changed"] is False
            assert repeated["power_state"] == "off"
            assert state_db.execute(
                "SELECT COUNT(*) FROM console_events WHERE event_type='console_powered_off'"
            ).fetchone()[0] == off_count
        # An event failure must not leave the empty console powered on.
        reject_event_and_run(root, emulator, "console_powered_on_empty",
                             "power", "on")
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            assert state_db.execute(
                "SELECT power_state FROM console_state WHERE id=1"
            ).fetchone()[0] == "off"

        # Rewriting the power state after its UPDATE must roll back the event.
        reject_rewritten_state(root, emulator, root / "State" / "console_state.db",
                               "CREATE TRIGGER rewrite_state AFTER UPDATE OF power_state ON console_state "
                               "WHEN NEW.power_state='on' BEGIN UPDATE console_state SET power_state='off' WHERE id=1; END",
                               "power", "on")
        assert run(root, emulator, "status")["power_state"] == "off"

        # Make a small valid-looking loose GBA ROM with a title in its header.
        rom = bytearray(0x200)
        rom[0xA0:0xAC] = b"TEST MARIO  "
        (cartridges / "Mario.gba").write_bytes(rom)
        (cartridges / "Second.gba").write_bytes(rom)
        # Links are not physical loose cartridges, and inventory discovery
        # must never read a target outside this device's cartridge folder.
        outside_rom = Path(temp) / "external.gba"
        outside_rom.write_bytes(rom)
        (cartridges / "External.gba").symlink_to(outside_rom)
        (cartridges / "Alias.gba").symlink_to(cartridges / "Mario.gba")
        untrusted = run(root, emulator, "insert", "External.gba", expect_ok=False)
        assert "symbolic links" in untrusted["message"]
        alias = run(root, emulator, "insert", "Alias.gba", expect_ok=False)
        assert "symbolic links" in alias["message"]

        listed = run(root, emulator, "list")
        assert {item["filename"] for item in listed} == {"Mario.gba", "Second.gba"}
        assert all(item["location"] == "pockets" for item in listed)
        # A legacy inventory row may predate the symlink-discovery fix. Keep
        # its history while refusing to assert current file availability or
        # record a physical movement of an external linked ROM.
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            state_db.execute(
                "INSERT INTO cartridge_inventory(filename,title,location,discovered_at,updated_at) "
                "VALUES(?,?,'pockets',?,?)",
                ("External.gba", "historical linked cartridge",
                 "2001-01-01T00:00:00Z", "2001-01-01T00:00:00Z"),
            )
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            state_db.execute(
                "INSERT INTO cartridge_inventory(filename,title,location,discovered_at,updated_at) "
                "VALUES(?,?,'pockets',?,?)",
                (str(outside_rom), "historical absolute path",
                 "2001-01-01T00:00:00Z", "2001-01-01T00:00:00Z"),
            )
        legacy_list = run(root, emulator, "list")
        external_entry = next(item for item in legacy_list if item["filename"] == str(outside_rom))
        assert external_entry["file_available"] is False
        linked_entry = next(item for item in legacy_list
                            if item["filename"] == "External.gba")
        assert linked_entry["file_available"] is False
        rejected = run(root, emulator, "move", "External.gba", "shelf", expect_ok=False)
        assert "linked ROM" in rejected["message"]
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            assert state_db.execute(
                "SELECT location,updated_at FROM cartridge_inventory WHERE filename='External.gba'"
            ).fetchone() == ("pockets", "2001-01-01T00:00:00Z")
        # A disappeared cartridge keeps its historical row, but cannot move.
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            before = state_db.execute(
                "SELECT location,updated_at FROM cartridge_inventory WHERE filename='Second.gba'"
            ).fetchone()
            moves = state_db.execute(
                "SELECT COUNT(*) FROM console_events WHERE event_type='cartridge_moved'"
            ).fetchone()[0]
            (cartridges / "Second.gba").unlink()
            missing = next(item for item in run(root, emulator, "list")
                           if item["filename"] == "Second.gba")
            assert missing["file_available"] is False
            rejected = run(root, emulator, "move", "Second.gba", "shelf", expect_ok=False)
            assert "unavailable" in rejected["message"]
            assert state_db.execute(
                "SELECT location,updated_at FROM cartridge_inventory WHERE filename='Second.gba'"
            ).fetchone() == before
            assert state_db.execute(
                "SELECT COUNT(*) FROM console_events WHERE event_type='cartridge_moved'"
            ).fetchone()[0] == moves
            (cartridges / "Second.gba").write_bytes(rom)
        # Reading an unchanged inventory must not overwrite the last-change
        # timestamp. Previously every status/list call silently rewrote it.
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            state_db.execute(
                "UPDATE cartridge_inventory SET updated_at=? WHERE filename=?",
                ("2001-01-01T00:00:00Z", "Mario.gba"),
            )
        run(root, emulator, "status")
        run(root, emulator, "list")
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            assert state_db.execute(
                "SELECT updated_at FROM cartridge_inventory WHERE filename='Mario.gba'"
            ).fetchone()[0] == "2001-01-01T00:00:00Z"
        # Failed event admission rolls the physical move back.
        reject_event_and_run(root, emulator, "cartridge_moved",
                             "move", "Mario.gba", "shelf")
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            assert state_db.execute(
                "SELECT location FROM cartridge_inventory WHERE filename='Mario.gba'"
            ).fetchone()[0] == "pockets"
        reject_rewritten_state(root, emulator, root / "State" / "console_state.db",
                               "CREATE TRIGGER rewrite_state AFTER UPDATE OF location ON cartridge_inventory "
                               "WHEN NEW.location='shelf' BEGIN UPDATE cartridge_inventory SET location='box' WHERE filename=NEW.filename; END",
                               "move", "Mario.gba", "shelf")
        assert next(item for item in run(root, emulator, "list") if item["filename"] == "Mario.gba")["location"] == "pockets"
        moved = run(root, emulator, "move", "Mario.gba", "shelf")
        assert moved["ok"] is True
        result = run(root, emulator, "insert", "Mario.gba", expect_ok=False)
        assert "Retrieve it first" in result["message"]
        run(root, emulator, "move", "Mario.gba", "pockets")
        # The two SQLite files and the event log must all reject a failed insert.
        reject_event_and_run(root, emulator, "cartridge_inserted",
                             "insert", "Mario.gba")
        with sqlite3.connect(root / "gameboy.db") as cartridge_db:
            assert cartridge_db.execute(
                "SELECT rom_path FROM cartridge_slot WHERE id=1"
            ).fetchone()[0] is None
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            assert state_db.execute(
                "SELECT location FROM cartridge_inventory WHERE filename='Mario.gba'"
            ).fetchone()[0] == "pockets"
        reject_rewritten_state(root, emulator, root / "gameboy.db",
                               "CREATE TRIGGER rewrite_state AFTER UPDATE OF rom_path ON cartridge_slot "
                               "WHEN NEW.rom_path IS NOT NULL BEGIN UPDATE cartridge_slot SET rom_title='wrong' WHERE id=1; END",
                               "insert", "Mario.gba")
        assert run(root, emulator, "status")["cartridge_inserted"] is False
        assert next(item for item in run(root, emulator, "list") if item["filename"] == "Mario.gba")["location"] == "pockets"
        result = run(root, emulator, "insert", "Mario.gba")
        assert result["cartridge_inserted"] is True
        assert result["cartridge_title"].strip() == "TEST MARIO"

        verified = run(root, emulator, "verify")
        assert verified["ok"] is True
        assert verified["checks"]["slot_rom_exists"] is True
        assert "TEST MARIO" in verified["message"]

        # The inserted filename can be replaced after insertion. Verification
        # and startup must enforce the same loose-file contract as insertion.
        inserted_rom = cartridges / "Mario.gba"
        inserted_rom.unlink()
        inserted_rom.symlink_to(cartridges / "Second.gba")
        try:
            verified = run(root, emulator, "verify", expect_ok=False)
            assert not verified["checks"]["slot_rom_exists"]
            assert "symbolic links" in verified["message"]
            refused = run(root, emulator, "power", "on", expect_ok=False)
            assert "symbolic links" in refused["message"] and refused["power_state"] == "off"
            assert not launch_pid.exists()
        finally:
            inserted_rom.unlink()
        inserted_rom.write_bytes(b"too small")
        verified = run(root, emulator, "verify", expect_ok=False)
        assert "too small" in verified["message"]
        refused = run(root, emulator, "power", "on", expect_ok=False)
        assert "too small" in refused["message"] and refused["power_state"] == "off"
        assert not launch_pid.exists()
        inserted_rom.write_bytes(rom)

        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            state_db.execute(
                "CREATE TRIGGER reject_game_start BEFORE INSERT ON console_events "
                "WHEN NEW.event_type='game_session_started' BEGIN SELECT RAISE(IGNORE); END"
            )
            result = run(root, emulator, "power", "on", expect_ok=False)
            assert result["power_state"] == "off" and result["emulator_pid"] is None
            assert "game_session_started was not recorded" in result["message"]
            assert state_db.execute(
                "SELECT COUNT(*) FROM console_events WHERE event_type='console_powered_on'"
            ).fetchone()[0] == 0
            assert state_db.execute("SELECT COUNT(*) FROM console_pending_launch").fetchone()[0] == 0
            failed_pid = int(launch_pid.read_text(encoding="utf-8"))
            try:
                os.kill(failed_pid, 0)
            except ProcessLookupError:
                pass
            else:
                raise AssertionError("mGBA survived a rejected launch transaction")
            state_db.execute("DROP TRIGGER reject_game_start")

        result = run(root, emulator, "power", "on")
        assert result["power_state"] == "on"
        assert result["game_running"] is True
        assert result["power_changed"] is True
        assert result["emulator_pid"] is not None
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            assert state_db.execute("SELECT COUNT(*) FROM console_pending_launch").fetchone()[0] == 0
        for _ in range(20):
            if launch_args.is_file():
                break
            time.sleep(0.025)
        assert launch_args.is_file(), "mGBA launcher did not record its argv"
        launched_args = json.loads(launch_args.read_text(encoding="utf-8"))
        assert launched_args[-1] == str(cartridges / "Mario.gba"), launched_args
        assert str(cartridges / "Second.gba") not in launched_args

        # Cartridge replacement while powered on is rejected and changes nothing.
        result = run(root, emulator, "insert", "Second.gba", expect_ok=False)
        assert "Turn it off" in result["message"]
        assert Path(result["cartridge_path"]).name == "Mario.gba"

        result = run(root, emulator, "eject", expect_ok=False)
        assert result["cartridge_inserted"] is True

        # Only a trusted adapter API can enqueue a verified virtual event.
        os.environ["R2_GAMEBOY_ROOT"] = str(root)
        os.environ["R2_MGBA_EXECUTABLE"] = str(emulator)
        spec = importlib.util.spec_from_file_location("r2_gameboy_console", CONSOLE)
        assert spec and spec.loader
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        device_db = module.connect()
        # The physical slot and event/inventory databases must be committed
        # through a SQLite rollback super-journal even after power failure.
        for schema in ("main", "cartridge"):
            assert device_db.execute(
                f"PRAGMA {schema}.journal_mode"
            ).fetchone()[0].lower() == "delete"
            assert device_db.execute(
                f"PRAGMA {schema}.synchronous"
            ).fetchone()[0] == 2
        event_id = module.record_verified_game_event(
            device_db, "coin_collected", "Mario collected a coin.",
            "Observed coin counter increase from 12 to 13.",
            "adapter:test-mario"
        )
        pending = module.pending_verified_events(device_db)
        assert len(pending) == 1
        assert pending[0]["event_id"] == event_id
        assert pending[0]["context"] == "virtual"
        assert pending[0]["verified"] is True
        assert pending[0]["evidence_source"] == "adapter:test-mario"
        # A successful SQLite step is not proof that the exact adapter event
        # survived its trigger or that acknowledgement changed only delivery state.
        original_event = module.event_payload(device_db, event_id)
        token = pending[0]["delivery_token"]
        delivery_id = pending[0]["delivery_id"]
        assert len(delivery_id) == 32 and all(ch in "0123456789abcdef" for ch in delivery_id)
        assert len(token) == 64
        assert not module.acknowledge_verified_event(device_db, event_id, "")
        assert not module.acknowledge_verified_event(device_db, event_id, "g" * 64)
        assert not module.acknowledge_verified_event(device_db, event_id, "0" * 64)
        # A row modified between the outbox read and acknowledgement must
        # remain pending, even if its numeric event ID is unchanged.
        with device_db:
            device_db.execute("UPDATE console_events SET details=? WHERE id=?",
                              ("Changed after delivery", event_id))
        assert not module.acknowledge_verified_event(device_db, event_id, token)
        changed = module.pending_verified_events(device_db)
        assert len(changed) == 1 and changed[0]["delivery_token"] != token
        with device_db:
            device_db.execute("UPDATE console_events SET details=? WHERE id=?",
                              (original_event[4], event_id))
        assert module.pending_verified_events(device_db) == pending
        for mutation in (
            "UPDATE console_events SET life_log_synced=0 WHERE id=NEW.id;",
            "UPDATE console_events SET summary='rewritten' WHERE id=NEW.id;",
            "UPDATE console_events SET evidence_source='adapter:other' WHERE id=NEW.id;",
            "UPDATE console_events SET delivery_id=NULL WHERE id=NEW.id;",
            "DELETE FROM console_events WHERE id=NEW.id;",
        ):
            device_db.execute(
                "CREATE TRIGGER mutate_ack AFTER UPDATE OF life_log_synced ON console_events "
                f"BEGIN {mutation} END"
            )
            try:
                module.acknowledge_verified_event(device_db, event_id, token)
            except sqlite3.IntegrityError:
                pass
            else:
                raise AssertionError("Rewritten acknowledgement was accepted")
            finally:
                device_db.execute("DROP TRIGGER mutate_ack")
            assert module.event_payload(device_db, event_id) == original_event
            assert module.pending_verified_events(device_db) == pending

        before_count = device_db.execute("SELECT COUNT(*) FROM console_events").fetchone()[0]
        for mutation in (
            "UPDATE console_events SET summary='rewritten' WHERE id=NEW.id;",
            "UPDATE console_events SET verified=0 WHERE id=NEW.id;",
            "UPDATE console_events SET delivery_id=NULL WHERE id=NEW.id;",
            "UPDATE console_events SET life_log_synced=1 WHERE id=NEW.id;",
            "DELETE FROM console_events WHERE id=NEW.id;",
        ):
            device_db.execute(
                "CREATE TRIGGER mutate_event AFTER INSERT ON console_events "
                f"WHEN NEW.event_type='coin_collected' BEGIN {mutation} END"
            )
            try:
                module.record_verified_game_event(
                    device_db, "coin_collected", "Another coin.", "Counter increased.",
                    "adapter:test-mario",
                )
            except sqlite3.IntegrityError:
                pass
            else:
                raise AssertionError("Rewritten adapter event was accepted")
            finally:
                device_db.execute("DROP TRIGGER mutate_event")
            assert device_db.execute("SELECT COUNT(*) FROM console_events").fetchone()[0] == before_count
            assert module.pending_verified_events(device_db) == pending
        assert module.acknowledge_verified_event(device_db, event_id, token) is True
        assert module.pending_verified_events(device_db) == []
        assert device_db.execute("SELECT delivery_id FROM console_events WHERE id=?",
                                 (event_id,)).fetchone()[0] == delivery_id
        # A second event with identical observable data still owns its own
        # durable identity; the first event's token cannot acknowledge it.
        second_id = module.record_verified_game_event(
            device_db, "coin_collected", "Mario collected a coin.",
            "Observed coin counter increase from 12 to 13.", "adapter:test-mario")
        second = module.pending_verified_events(device_db)[0]
        assert second["event_id"] == second_id
        assert second["delivery_id"] != delivery_id
        assert not module.acknowledge_verified_event(device_db, second_id, token)
        assert module.acknowledge_verified_event(device_db, second_id, second["delivery_token"])
        assert module.pending_verified_events(device_db) == []
        # A finite delivery sweep never extends to events recorded later.
        ids = [module.record_verified_game_event(
            device_db, "coin_collected", f"Page fixture {i}",
            f"Distinct evidence {i}", "adapter:test-mario") for i in range(2)]
        page = module.pending_verified_event_page(device_db, 0, 0)
        assert page["through"] == ids[1]
        assert [row["event_id"] for row in page["events"]] == ids[:1]
        late = module.record_verified_game_event(
            device_db, "coin_collected", "Late arrival",
            "Evidence after the captured boundary", "adapter:test-mario")
        # Advance past a failed first delivery without acknowledging it.
        next_page = module.pending_verified_event_page(device_db, ids[0], page["through"])
        assert [row["event_id"] for row in next_page["events"]] == ids[1:]
        assert module.acknowledge_verified_event(
            device_db, ids[1], next_page["events"][0]["delivery_token"])
        assert module.pending_verified_event_page(
            device_db, ids[1], page["through"])["events"] == []
        retry = module.pending_verified_event_page(device_db, 0, 0)
        assert retry["through"] == late
        assert retry["events"] == page["events"]
        assert module.acknowledge_verified_event(
            device_db, ids[0], retry["events"][0]["delivery_token"])
        last = module.pending_verified_event_page(device_db, ids[0], late)
        assert [row["event_id"] for row in last["events"]] == [late]
        assert module.acknowledge_verified_event(
            device_db, late, last["events"][0]["delivery_token"])
        assert module.pending_verified_event_page(device_db, 0, 0) == {
            "through": 0, "events": []}
        # A live session is not retired merely because identity is unreadable
        # or a stop request returned without confirmed process exit.
        active = module.state_row(device_db)
        pid = active["emulator_pid"]
        ticks = active["emulator_start_ticks"]
        assert module.open_owned_emulator_pidfd(pid, ticks + 1) is None
        fd = module.open_owned_emulator_pidfd(pid, ticks)
        assert fd is not None
        try:
            assert not module.wait_for_emulator_exit(fd, 0)
        finally:
            os.close(fd)
        with patch.object(module, "process_start_ticks",
                          side_effect=module.ProcessIdentityError("identity read failed")):
            try:
                module.reconcile(device_db)
            except module.ProcessIdentityError:
                pass
            else:
                raise AssertionError("Unobservable emulator was treated as exited")
        assert tuple(module.state_row(device_db)) == tuple(active)
        event_count = device_db.execute("SELECT COUNT(*) FROM console_events").fetchone()[0]
        with patch.object(module, "wait_for_emulator_exit", return_value=False), \
             patch.object(module.signal, "pidfd_send_signal"), \
             patch.object(module.shutil, "which", return_value=None):
            stop = module.power_off(device_db)
        assert not stop["ok"] and "exit was not confirmed" in stop["message"]
        assert tuple(module.state_row(device_db)) == tuple(active)
        assert device_db.execute("SELECT COUNT(*) FROM console_events").fetchone()[0] == event_count
        assert module.process_matches(pid, ticks)
        assert active["emulator_boot_id"] == module.linux_boot_id()
        # A copied or restored row from another boot must not claim this live
        # process. A legacy row with no boot evidence must not adopt it.
        boot_fixture = dict(active)
        boot_fixture["emulator_boot_id"] = "00000000-0000-4000-8000-000000000000"
        with patch.object(module, "process_matches", side_effect=AssertionError("wrong boot probed PID")):
            assert not module.active_process_matches(boot_fixture)
        for invalid_boot in (None, "not-a-boot-id"):
            boot_fixture["emulator_boot_id"] = invalid_boot
            try:
                module.active_process_matches(boot_fixture)
            except module.ProcessIdentityError:
                pass
            else:
                raise AssertionError("Unverified historical process was adopted")
        assert module.active_process_matches(active)

        # Exercise controller ownership using the real live emulator fixture
        # and actual pidfd, but no X display. A failed keydown still needs
        # release; a changed window owner must never receive input.
        def controller_case(mode):
            calls = []
            owner_reads = 0

            def xdotool(args, **kwargs):
                nonlocal owner_reads
                action = args[1]
                calls.append(action)
                if action == "search":
                    return subprocess.CompletedProcess(args, 0, stdout="42\n")
                if action == "getwindowpid":
                    owner_reads += 1
                    wrong = (mode == "wrong-owner" or
                             (mode == "replaced-after-activate" and owner_reads == 2) or
                             (mode == "replaced-before-release" and owner_reads == 3))
                    return subprocess.CompletedProcess(args, 0, stdout=str(pid + 1 if wrong else pid) + "\n")
                if action == "keydown" and mode == "failed-keydown":
                    raise subprocess.CalledProcessError(1, args)
                if action == "keydown" and mode == "cancelled":
                    module.request_command_cancel(0, None)
                return subprocess.CompletedProcess(args, 0)

            before = device_db.execute(
                "SELECT COUNT(*) FROM console_events WHERE event_type='controller_input'"
            ).fetchone()[0]
            try:
                with patch.object(module.shutil, "which", return_value="/mock/xdotool"), \
                     patch.object(module.subprocess, "run", side_effect=xdotool):
                    result = module.press_button(device_db, "A", 1)
            finally:
                module._command_cancelled = False
            after = device_db.execute(
                "SELECT COUNT(*) FROM console_events WHERE event_type='controller_input'"
            ).fetchone()[0]
            assert result["ok"] == (mode == "success"), (mode, result)
            assert after - before == (1 if mode == "success" else 0)
            return calls

        assert controller_case("success") == [
            "search", "getwindowpid", "windowactivate", "getwindowpid",
            "keydown", "getwindowpid", "keyup"]
        assert controller_case("wrong-owner") == ["search", "getwindowpid"]
        assert controller_case("replaced-after-activate") == [
            "search", "getwindowpid", "windowactivate", "getwindowpid"]
        assert controller_case("failed-keydown")[-2:] == ["getwindowpid", "keyup"]
        assert controller_case("cancelled")[-2:] == ["getwindowpid", "keyup"]
        assert "keyup" not in controller_case("replaced-before-release")

        device_db.close()
        # A duplicate/unknown acknowledgement must not claim that a pending
        # factual event was changed. The CLI contract is what the C bridge sees.
        refused_ack = run(root, emulator, "ack_event", str(event_id), expect_ok=False)
        assert refused_ack["ok"] is False
        assert refused_ack["message"] == "No matching pending verified event was acknowledged."

        # Power off ends the emulator session but does not eject the cartridge.
        result = run(root, emulator, "power", "off")
        assert result["power_state"] == "off"
        assert result["cartridge_inserted"] is True
        assert result["emulator_pid"] is None
        assert "No in-game save command or save state" in result["message"]
        result = run(root, emulator, "insert", "Second.gba", expect_ok=False)
        assert "Eject it before inserting another game" in result["message"]
        reject_event_and_run(root, emulator, "cartridge_ejected", "eject")
        with sqlite3.connect(root / "gameboy.db") as cartridge_db:
            assert cartridge_db.execute(
                "SELECT rom_path FROM cartridge_slot WHERE id=1"
            ).fetchone()[0] == str(cartridges / "Mario.gba")
        with sqlite3.connect(root / "State" / "console_state.db") as state_db:
            assert state_db.execute(
                "SELECT location FROM cartridge_inventory WHERE filename='Mario.gba'"
            ).fetchone()[0] == "slot"
        reject_rewritten_state(root, emulator, root / "gameboy.db",
                               "CREATE TRIGGER rewrite_state AFTER UPDATE OF rom_path ON cartridge_slot "
                               "WHEN NEW.rom_path IS NULL BEGIN UPDATE cartridge_slot SET rom_path=OLD.rom_path WHERE id=1; END",
                               "eject")
        assert run(root, emulator, "status")["cartridge_inserted"] is True
        assert next(item for item in run(root, emulator, "list") if item["filename"] == "Mario.gba")["location"] == "slot"
        run(root, emulator, "eject")
        result = run(root, emulator, "status")
        assert result["power_state"] == "off"
        assert result["cartridge_inserted"] is False
        assert result["game_running"] is False
        listed = run(root, emulator, "list")
        mario = next(item for item in listed if item["filename"] == "Mario.gba")
        assert mario["location"] == "pockets"

        # gameboy.db is only the single cartridge slot; no history or power
        # state is stored in it. Runtime/event data belongs in State/.
        slot_db = sqlite3.connect(root / "gameboy.db")
        tables = {row[0] for row in slot_db.execute(
            "SELECT name FROM sqlite_master WHERE type='table'"
        )}
        assert tables == {"cartridge_slot"}
        slot = slot_db.execute(
            "SELECT rom_path, rom_title FROM cartridge_slot WHERE id=1"
        ).fetchone()
        assert slot == (None, None)
        slot_db.close()
        state_db = sqlite3.connect(root / "State" / "console_state.db")
        inventory_tables = {row[0] for row in state_db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        assert "cartridge_inventory" in inventory_tables
        state_db.close()
        assert (root / "State" / "console_state.db").is_file()

        # A pre-upgrade installation may have the original power-state table,
        # a provenance-free event log, and a minimal cartridge inventory.
        # Opening it must preserve old rows and make current writes work.
        legacy_root = Path(temp) / "legacy-device"
        (legacy_root / "State").mkdir(parents=True)
        legacy_cartridge = sqlite3.connect(legacy_root / "gameboy.db")
        legacy_cartridge.executescript("""
            CREATE TABLE cartridge_slot (
                id INTEGER PRIMARY KEY CHECK (id=1),
                rom_path TEXT,
                rom_title TEXT
            );
            INSERT INTO cartridge_slot(id,rom_path,rom_title) VALUES(1,NULL,NULL);
        """)
        # Preserve existing files created by earlier versions in WAL mode;
        # the first new connection must checkpoint/convert, not recreate.
        assert legacy_cartridge.execute(
            "PRAGMA journal_mode=WAL"
        ).fetchone()[0].lower() == "wal"
        legacy_cartridge.close()
        legacy_state = sqlite3.connect(
            legacy_root / "State" / "console_state.db"
        )
        legacy_state.executescript("""
            CREATE TABLE console_state (
                id INTEGER PRIMARY KEY CHECK (id=1),
                power_state TEXT NOT NULL DEFAULT 'off',
                emulator_pid INTEGER
            );
            INSERT INTO console_state(id,power_state,emulator_pid)
                VALUES(1,'off',NULL);
            CREATE TABLE console_events (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                timestamp TEXT NOT NULL,
                context TEXT NOT NULL,
                event_type TEXT NOT NULL,
                summary TEXT NOT NULL,
                details TEXT,
                game_title TEXT,
                session_id TEXT
            );
            INSERT INTO console_events(timestamp,context,event_type,summary)
                VALUES('2020-01-01T00:00:00Z','system','legacy','keep this event');
            CREATE TABLE cartridge_inventory (
                filename TEXT PRIMARY KEY COLLATE NOCASE,
                title TEXT NOT NULL
            );
            INSERT INTO cartridge_inventory(filename,title)
                VALUES('Old.gba','Old Game');
        """)
        assert legacy_state.execute(
            "PRAGMA journal_mode=WAL"
        ).fetchone()[0].lower() == "wal"
        legacy_state.close()

        result = run(legacy_root, emulator, "status")
        assert result["power_state"] == "off"
        os.environ["R2_GAMEBOY_ROOT"] = str(legacy_root)
        os.environ.pop("R2_GAMEBOY_DB", None)
        spec = importlib.util.spec_from_file_location(
            "r2_gameboy_legacy_migration", CONSOLE
        )
        assert spec and spec.loader
        legacy_module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(legacy_module)
        legacy_db = legacy_module.connect()
        for schema in ("main", "cartridge"):
            assert legacy_db.execute(
                f"PRAGMA {schema}.journal_mode"
            ).fetchone()[0].lower() == "delete"
        slot_columns = {
            row[1] for row in legacy_db.execute(
                "PRAGMA cartridge.table_info(cartridge_slot)"
            )
        }
        assert {"rom_path", "rom_title", "inserted_at"} <= slot_columns
        state_columns = {
            row[1] for row in legacy_db.execute("PRAGMA table_info(console_state)")
        }
        assert {"emulator_start_ticks", "emulator_boot_id", "game_started_at", "session_id"} <= state_columns
        event_columns = {
            row[1] for row in legacy_db.execute("PRAGMA table_info(console_events)")
        }
        assert {"evidence_source", "delivery_id", "verified", "life_log_synced"} <= event_columns
        inventory_columns = {
            row[1] for row in legacy_db.execute("PRAGMA table_info(cartridge_inventory)")
        }
        assert {"location", "discovered_at", "updated_at"} <= inventory_columns
        assert legacy_db.execute(
            "SELECT summary FROM console_events WHERE event_type='legacy'"
        ).fetchone()[0] == "keep this event"
        assert tuple(legacy_db.execute(
            "SELECT title,location FROM cartridge_inventory WHERE filename='Old.gba'"
        ).fetchone()) == ("Old Game", "pockets")
        legacy_module.record_event(
            legacy_db, "system", "migration_write", "Legacy database remains writable."
        )
        assert legacy_db.execute(
            "SELECT COUNT(*) FROM console_events WHERE event_type='migration_write'"
        ).fetchone()[0] == 1
        legacy_db.close()

    print("Game Boy console state-machine smoke test passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
