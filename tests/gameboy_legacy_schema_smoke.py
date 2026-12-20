#!/usr/bin/env python3
"""Exercise additive migrations for legacy Game Boy SQLite schemas."""
from __future__ import annotations

import importlib.util
import os
import sqlite3
import tempfile
from pathlib import Path
from contextlib import closing


REPO = Path(__file__).resolve().parents[1]
CONSOLE = REPO / "GameBoyAdvance.py"


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="r2-gameboy-legacy-") as temp:
        root = Path(temp) / "device"
        state_dir = root / "State"
        state_dir.mkdir(parents=True)
        (root / "Cartridges").mkdir()

        os.environ["R2_GAMEBOY_ROOT"] = str(root)
        os.environ["R2_GAMEBOY_DB"] = str(root / "gameboy.db")

        # Old cartridge DB: the slot table predates its metadata columns.
        cartridge_db = sqlite3.connect(root / "gameboy.db")
        cartridge_db.executescript("""
            CREATE TABLE cartridge_slot (
                id INTEGER PRIMARY KEY CHECK (id = 1)
            );
            INSERT INTO cartridge_slot(id) VALUES (1);

            -- Legacy releases stored these tables alongside cartridge_slot.
            CREATE TABLE console_state (
                id INTEGER PRIMARY KEY CHECK (id = 1),
                power_state TEXT NOT NULL DEFAULT 'off'
            );
            INSERT INTO console_state(id, power_state) VALUES (1, 'on');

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
            INSERT INTO console_events(id, timestamp, context, event_type, summary, details)
            VALUES (1, '2023-01-01T00:00:00+00:00', 'system', 'legacy_combined_boot',
                    'legacy combined event retained', 'source database history');
            INSERT INTO console_events(id, timestamp, context, event_type, summary, details)
            VALUES (2, '2023-01-01T01:00:00+00:00', 'system', 'legacy_combined_event_2',
                    'legacy event with a non-colliding adjacent ID', 'source database history');
            INSERT INTO console_events(id, timestamp, context, event_type, summary, details)
            VALUES (7, '2023-01-02T00:00:00+00:00', 'system', 'legacy_combined_event_7',
                    'legacy event with non-colliding ID', 'source database history');

            CREATE TABLE cartridge_inventory (filename TEXT PRIMARY KEY COLLATE NOCASE);
            INSERT INTO cartridge_inventory(filename) VALUES ('Legacy.gba');
        """)
        cartridge_db.commit()
        cartridge_db.close()

        # Old state DB: preserve existing console state, event history, and
        # cartridge inventory while adding fields required by current code.
        state_path = state_dir / "console_state.db"
        legacy = sqlite3.connect(state_path)
        legacy.executescript("""
            CREATE TABLE console_state (
                id INTEGER PRIMARY KEY CHECK (id = 1),
                power_state TEXT NOT NULL DEFAULT 'off'
            );
            INSERT INTO console_state(id, power_state) VALUES (1, 'off');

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
            INSERT INTO console_events(timestamp, context, event_type, summary, details)
            VALUES ('2024-01-02T03:04:05+00:00', 'system', 'legacy_boot',
                    'legacy event retained', 'older schema fixture');

            CREATE TABLE cartridge_inventory (
                filename TEXT PRIMARY KEY COLLATE NOCASE
            );
            INSERT INTO cartridge_inventory(filename) VALUES ('Target.gba');
        """)
        legacy.commit()
        legacy.close()

        spec = importlib.util.spec_from_file_location("r2_gameboy_legacy", CONSOLE)
        assert spec and spec.loader
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)

        db = module.connect()
        try:
            state = db.execute(
                "SELECT id, power_state, emulator_pid, session_id FROM console_state WHERE id=1"
            ).fetchone()
            assert state is not None and state["power_state"] == "off"
            assert state["emulator_pid"] is None and state["session_id"] is None

            old_event = db.execute(
                "SELECT timestamp, summary, verified, life_log_synced "
                "FROM console_events WHERE event_type='legacy_boot'"
            ).fetchone()
            assert old_event is not None
            assert old_event["summary"] == "legacy event retained"
            assert old_event["verified"] == 0 and old_event["life_log_synced"] == 0
            assert db.execute("SELECT delivery_id FROM console_events WHERE event_type='legacy_boot'").fetchone()[0] is None

            combined_event = db.execute(
                "SELECT summary, verified, life_log_synced FROM console_events "
                "WHERE event_type='legacy_combined_boot'"
            ).fetchone()
            assert combined_event is not None
            assert combined_event["summary"] == "legacy combined event retained"
            assert combined_event["verified"] == 0 and combined_event["life_log_synced"] == 0
            assert db.execute("SELECT delivery_id FROM console_events WHERE event_type='legacy_combined_boot'").fetchone()[0] is None
            assert db.execute(
                "SELECT id FROM console_events WHERE event_type='legacy_combined_event_7'"
            ).fetchone()[0] == 7
            assert db.execute(
                "SELECT id FROM console_events WHERE event_type='legacy_combined_event_2'"
            ).fetchone()[0] == 2
            assert db.execute(
                "SELECT id FROM console_events WHERE event_type='legacy_combined_boot'"
            ).fetchone()[0] > 7


            old_cartridge = db.execute(
                "SELECT filename, title, location, discovered_at, updated_at "
                "FROM cartridge_inventory WHERE filename='Legacy.gba'"
            ).fetchone()
            assert old_cartridge is not None
            assert old_cartridge["filename"] == "Legacy.gba"
            assert old_cartridge["title"] == ""
            assert old_cartridge["location"] == "pockets"
            assert db.execute(
                "SELECT COUNT(*) FROM cartridge_inventory WHERE filename='Target.gba'"
            ).fetchone()[0] == 1

            # Exercise real post-migration writes, not just column presence.
            module.record_event(db, "system", "post_migration_write",
                                "new event after legacy migration",
                                "legacy schema compatibility test")
            db.execute(
                "UPDATE cartridge.cartridge_slot SET rom_path=?, rom_title=?, inserted_at=? WHERE id=1",
                (str(root / "Cartridges" / "Legacy.gba"), "Legacy Cartridge",
                 "2026-10-27T23:00:00+00:00"),
            )
            db.execute(
                "INSERT INTO cartridge_inventory(filename,title,location,discovered_at,updated_at) "
                "VALUES(?,?,?,?,?)",
                ("New.gba", "New Cartridge", "pockets", "2026-10-27", "2026-10-27"),
            )
            db.commit()

            assert db.execute(
                "SELECT COUNT(*) FROM console_events WHERE event_type='post_migration_write'"
            ).fetchone()[0] == 1
            slot = db.execute(
                "SELECT rom_path, rom_title FROM cartridge.cartridge_slot WHERE id=1"
            ).fetchone()
            assert slot is not None and slot["rom_title"] == "Legacy Cartridge"
            assert db.execute(
                "SELECT COUNT(*) FROM cartridge_inventory WHERE filename IN ('Legacy.gba','Target.gba','New.gba')"
            ).fetchone()[0] == 3
            assert db.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
            assert db.execute("PRAGMA cartridge.integrity_check").fetchone()[0] == "ok"

            # Migration is copy-only: the original combined DB remains readable.
            source = sqlite3.connect(root / "gameboy.db")
            try:
                assert source.execute(
                    "SELECT COUNT(*) FROM console_events WHERE event_type='legacy_combined_boot'"
                ).fetchone()[0] == 1
                assert source.execute(
                    "SELECT COUNT(*) FROM cartridge_inventory WHERE filename='Legacy.gba'"
                ).fetchone()[0] == 1
            finally:
                source.close()
        finally:
            db.close()

    # Fresh installations must not receive a migration marker before an old
    # combined database is ever present at the configured cartridge path.
    with tempfile.TemporaryDirectory(prefix="r2-gameboy-fresh-") as fresh:
        fresh_root = Path(fresh) / "device"
        os.environ["R2_GAMEBOY_ROOT"] = str(fresh_root)
        os.environ["R2_GAMEBOY_DB"] = str(fresh_root / "gameboy.db")
        fresh_spec = importlib.util.spec_from_file_location(
            "r2_gameboy_fresh", CONSOLE
        )
        assert fresh_spec and fresh_spec.loader
        fresh_module = importlib.util.module_from_spec(fresh_spec)
        fresh_spec.loader.exec_module(fresh_module)
        fresh_db = fresh_module.connect()
        try:
            assert fresh_db.execute(
                "SELECT COUNT(*) FROM console_migrations"
            ).fetchone()[0] == 0
        finally:
            fresh_db.close()

        # A combined event table with no numeric ID still has importable
        # history. Use a WITHOUT ROWID table to exercise that exact schema.
        with closing(sqlite3.connect(fresh_root / "gameboy.db")) as source:
            source.executescript("""
                CREATE TABLE console_events (
                    timestamp TEXT PRIMARY KEY,
                    context TEXT NOT NULL,
                    event_type TEXT NOT NULL,
                    summary TEXT NOT NULL
                ) WITHOUT ROWID;
                INSERT INTO console_events VALUES
                    ('2023-05-02T00:00:00', 'system', 'legacy_idless', 'second event'),
                    ('2023-05-01T00:00:00', 'system', 'legacy_idless', 'first event');
            """)
        for _ in range(2):
            with closing(fresh_module.connect()) as migrated:
                rows = migrated.execute(
                    "SELECT summary FROM console_events WHERE event_type='legacy_idless' ORDER BY id"
                ).fetchall()
                assert [row["summary"] for row in rows] == ["first event", "second event"]
                assert migrated.execute(
                    "SELECT count(*) FROM cartridge.console_events"
                ).fetchone()[0] == 2

    # Ignored/rewritten target rows and a rewritten migration marker must
    # roll back the entire import, preserving both source and target history.
    for trigger in (
        "CREATE TRIGGER break_import BEFORE INSERT ON console_events "
        "BEGIN SELECT RAISE(IGNORE); END",
        "CREATE TRIGGER break_import AFTER INSERT ON console_events "
        "BEGIN UPDATE console_events SET summary='rewritten' WHERE id=NEW.id; END",
        "CREATE TRIGGER break_import BEFORE INSERT ON cartridge_inventory "
        "BEGIN SELECT RAISE(IGNORE); END",
        "CREATE TRIGGER break_import AFTER INSERT ON console_migrations "
        "BEGIN UPDATE console_migrations SET completed_at='wrong'; END",
    ):
        with tempfile.TemporaryDirectory(prefix="r2-gameboy-migration-rollback-") as temp:
            device = Path(temp) / "device"
            os.environ["R2_GAMEBOY_ROOT"] = str(device)
            os.environ["R2_GAMEBOY_DB"] = str(device / "gameboy.db")
            spec = importlib.util.spec_from_file_location("r2_gameboy_rollback", CONSOLE)
            assert spec and spec.loader
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            with closing(module.connect()) as target:
                target.execute(trigger)
                target.commit()
            with closing(sqlite3.connect(device / "gameboy.db")) as source:
                source.executescript("""
                    CREATE TABLE console_events (
                        id INTEGER PRIMARY KEY, timestamp TEXT, context TEXT,
                        event_type TEXT, summary TEXT
                    );
                    INSERT INTO console_events VALUES (3,'2020-01-01','system','legacy','exact event');
                    CREATE TABLE cartridge_inventory (filename TEXT PRIMARY KEY);
                    INSERT INTO cartridge_inventory VALUES ('Old.gba');
                """)
            try:
                with closing(module.connect()):
                    raise AssertionError("Corrupt legacy import was accepted")
            except sqlite3.IntegrityError:
                pass
            with closing(sqlite3.connect(device / "State" / "console_state.db")) as target:
                assert target.execute("SELECT COUNT(*) FROM console_events").fetchone()[0] == 0
                assert target.execute("SELECT COUNT(*) FROM cartridge_inventory").fetchone()[0] == 0
                assert target.execute("SELECT COUNT(*) FROM console_migrations").fetchone()[0] == 0
                target.execute("DROP TRIGGER break_import")
                target.commit()
            with closing(module.connect()) as migrated:
                assert tuple(migrated.execute("SELECT id,summary FROM console_events").fetchone()) == (3, "exact event")
                assert tuple(migrated.execute(
                    "SELECT filename,title,location,discovered_at,updated_at FROM cartridge_inventory"
                ).fetchone()) == ("Old.gba", "", "pockets", "", "")
                assert migrated.execute("SELECT COUNT(*) FROM console_migrations").fetchone()[0] == 1

    # A fresh destination must preserve all supplied legacy metadata while
    # using neutral defaults only for columns absent from the source.
    with tempfile.TemporaryDirectory(prefix="r2-gameboy-partial-inventory-") as temp:
        device = Path(temp) / "device"
        device.mkdir()
        os.environ["R2_GAMEBOY_ROOT"] = str(device)
        os.environ["R2_GAMEBOY_DB"] = str(device / "gameboy.db")
        with closing(sqlite3.connect(device / "gameboy.db")) as source:
            source.executescript("""
                CREATE TABLE cartridge_inventory (
                    filename TEXT PRIMARY KEY, title TEXT, location TEXT, updated_at TEXT
                );
                INSERT INTO cartridge_inventory VALUES ('Known.gba','Original title','shelf','old timestamp');
            """)
        spec = importlib.util.spec_from_file_location("r2_gameboy_partial_inventory", CONSOLE)
        assert spec and spec.loader
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        for _ in range(2):
            with closing(module.connect()) as db:
                assert tuple(db.execute(
                    "SELECT filename,title,location,discovered_at,updated_at FROM cartridge_inventory"
                ).fetchone()) == ("Known.gba", "Original title", "shelf", "", "old timestamp")
                assert db.execute("SELECT COUNT(*) FROM cartridge_inventory").fetchone()[0] == 1
                assert db.execute("SELECT COUNT(*) FROM console_migrations").fetchone()[0] == 1

    # Each loose file is one cartridge, including Linux filenames which
    # differ only in case. Upgrade an existing NOCASE key without discarding
    # its original row, metadata, explicit index, or local trigger.
    with tempfile.TemporaryDirectory(prefix="r2-gameboy-filename-identity-") as temp:
        device = Path(temp) / "device"
        (device / "State").mkdir(parents=True)
        (device / "Cartridges").mkdir()
        os.environ["R2_GAMEBOY_ROOT"] = str(device)
        os.environ["R2_GAMEBOY_DB"] = str(device / "gameboy.db")
        with closing(sqlite3.connect(device / "State" / "console_state.db")) as old:
            old.executescript("""
                CREATE TABLE cartridge_inventory (
                    filename TEXT PRIMARY KEY COLLATE NOCASE,
                    title TEXT NOT NULL,
                    location TEXT NOT NULL DEFAULT 'pockets'
                        CHECK(location IN ('pockets','shelf','box','room','slot')),
                    discovered_at TEXT NOT NULL, updated_at TEXT NOT NULL
                );
                INSERT INTO cartridge_inventory(rowid,filename,title,location,discovered_at,updated_at)
                    VALUES(37,'Twin.gba','Original title','shelf','old discovery','old update');
                CREATE INDEX fixture_location ON cartridge_inventory(location);
                CREATE TRIGGER fixture_location_guard BEFORE UPDATE OF location ON cartridge_inventory
                    WHEN NEW.location='room' BEGIN SELECT RAISE(ABORT,'fixture'); END;
            """)
        spec = importlib.util.spec_from_file_location("r2_gameboy_filename_identity", CONSOLE)
        assert spec and spec.loader
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        with closing(module.connect()) as db:
            assert tuple(db.execute(
                "SELECT rowid,filename,title,location,discovered_at,updated_at FROM cartridge_inventory"
            ).fetchone()) == (37, "Twin.gba", "Original title", "shelf", "old discovery", "old update")
            assert db.execute(
                "SELECT COUNT(*) FROM sqlite_master WHERE name IN ('fixture_location','fixture_location_guard')"
            ).fetchone()[0] == 2
            assert module._inventory_key_collation(db) == "BINARY"
        for filename, title in (("Twin.gba", b"UPPER TITLE "), ("twin.gba", b"lower title ")):
            rom = bytearray(0x200)
            rom[0xA0:0xAC] = title
            (device / "Cartridges" / filename).write_bytes(rom)
        with closing(module.connect()) as db:
            listed = {item["filename"]: item for item in module.list_cartridges(db)}
            assert set(listed) == {"Twin.gba", "twin.gba"}
            assert (listed["Twin.gba"]["title"], listed["Twin.gba"]["location"]) == ("UPPER TITLE", "shelf")
            assert (listed["twin.gba"]["title"], listed["twin.gba"]["location"]) == ("lower title", "pockets")
            assert db.execute(
                "SELECT discovered_at FROM cartridge_inventory WHERE filename='Twin.gba'"
            ).fetchone()[0] == "old discovery"
            result = module.move_cartridge(db, "TWIN.gba", "box")
            assert not result["ok"] and "Ambiguous" in result["message"]
            assert module.insert_cartridge(db, "twin.gba")["ok"]
            # The other exact filename remains a separate loose cartridge,
            # even while the first is inserted in the single physical slot.
            assert module.move_cartridge(db, "Twin.gba", "box")["ok"]
            assert not module.move_cartridge(db, "twin.gba", "shelf")["ok"]
        with closing(module.connect()) as db:
            assert tuple(db.execute(
                "SELECT filename,location FROM cartridge_inventory WHERE filename='twin.gba'"
            ).fetchone()) == ("twin.gba", "slot")
            assert module.eject_cartridge(db)["ok"]
            assert [tuple(row) for row in db.execute(
                "SELECT filename,location FROM cartridge_inventory ORDER BY filename"
            )] == [("Twin.gba", "box"), ("twin.gba", "pockets")]
            assert db.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
            rom = bytearray(0x200)
            rom[0xA0:0xAC] = b"SINGLE TITLE"
            (device / "Cartridges" / "Single.gba").write_bytes(rom)
            assert module.move_cartridge(db, "SINGLE.gba", "shelf")["ok"]
            assert db.execute(
                "SELECT location FROM cartridge_inventory WHERE filename='Single.gba'"
            ).fetchone()[0] == "shelf"

    # Older insertion permitted a case-insensitive inventory match but
    # retained the exact inserted path in the slot. Exercise both old
    # split state and combined-state migration of that supported history.
    for combined in (False, True):
        with tempfile.TemporaryDirectory(prefix="r2-gameboy-legacy-slot-alias-") as temp:
            device = Path(temp) / "device"
            (device / "State").mkdir(parents=True)
            (device / "Cartridges").mkdir()
            os.environ["R2_GAMEBOY_ROOT"] = str(device)
            os.environ["R2_GAMEBOY_DB"] = str(device / "gameboy.db")
            with closing(sqlite3.connect(device / "gameboy.db")) as slot:
                slot.execute(
                    "CREATE TABLE cartridge_slot(id INTEGER PRIMARY KEY CHECK(id=1),"
                    "rom_path TEXT,rom_title TEXT,inserted_at TEXT)"
                )
                slot.execute(
                    "INSERT INTO cartridge_slot VALUES(1,?,'Inserted exact title','original insertion')",
                    (str(device / "Cartridges" / "twin.gba"),),
                )
                slot.commit()
            inventory_path = (device / "gameboy.db" if combined else
                              device / "State" / "console_state.db")
            with closing(sqlite3.connect(inventory_path)) as old:
                old.executescript("""
                    CREATE TABLE cartridge_inventory(
                        filename TEXT PRIMARY KEY COLLATE NOCASE,
                        title TEXT NOT NULL, location TEXT NOT NULL,
                        discovered_at TEXT NOT NULL, updated_at TEXT NOT NULL
                    );
                    INSERT INTO cartridge_inventory VALUES(
                        'Twin.gba','Old loose record','slot','original discovery','old alias update'
                    );
                """)
            spec = importlib.util.spec_from_file_location("r2_gameboy_slot_alias", CONSOLE)
            assert spec and spec.loader
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            for _ in range(2):
                with closing(module.connect()) as db:
                    assert [tuple(row) for row in db.execute(
                        "SELECT filename,title,location,updated_at FROM main.cartridge_inventory ORDER BY filename"
                    )] == [
                        ("Twin.gba", "Old loose record", "pockets", "old alias update"),
                        ("twin.gba", "Inserted exact title", "slot", "original insertion"),
                    ]
                    assert db.execute(
                        "SELECT discovered_at FROM main.cartridge_inventory WHERE filename='Twin.gba'"
                    ).fetchone()[0] == "original discovery"
                    assert tuple(db.execute(
                        "SELECT rom_path,rom_title,inserted_at FROM cartridge.cartridge_slot WHERE id=1"
                    ).fetchone()) == (str(device / "Cartridges" / "twin.gba"),
                                      "Inserted exact title", "original insertion")
                    assert db.execute("SELECT COUNT(*) FROM console_events").fetchone()[0] == 0
                    if combined:
                        assert tuple(db.execute(
                            "SELECT filename,location FROM cartridge.cartridge_inventory"
                        ).fetchone()) == ("Twin.gba", "slot")

    print("Legacy Game Boy cartridge/state schemas preserve existing data and accept new writes.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
