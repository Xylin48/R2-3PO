#!/usr/bin/env python3
"""V38/V39 executable compatibility gate, using only isolated local stores.

Build two immutable local Git revisions with and without the cognitive
compile flag. Exercise disabled -> enabled -> upgraded -> disabled ->
rollback -> upgraded operation against the SAME temporary native and
derived stores. The loopback scripted model is not real-model acceptance.
No checkout switch, Git network access, deployment, or live R2 paths.
"""
from __future__ import annotations

import argparse
from contextlib import closing, nullcontext
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import time

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility_common import BASELINE, REPO, OWNERS, git, archive, ro, extended_history, preserve_history
from r2_cognitive_classification_history import classification_history, verify_classification_history
from r2_cognitive_model_observation import ModelObservation, read_model_transcript
from r2_cognitive_native_conversation_receipt import (
    native_conversation_receipt, preserve_conversation_receipt, require_complete_archive,
)
from r2_cognitive_native_installation_receipt import (
    native_installation_receipt, preserve_native_installation, append_receipt, regular_identity,
)

CONTEXT = 8192
LEGACY_DIARY = (1, "Compatibility fixture original diary evidence.", "2024-01-01 15:00:00")
def build(source: Path, base: Path, name: str, enabled: bool, sanitize: bool,
          *, prepared_layout: bool = False, single_layout: bool = False) -> Path:
    # Use the same fixture compiler for both exact source revisions.
    # Retain production reflection cadence so waiting for the old
    # one-unit scheduler does not continually add accelerated diary work.
    env = os.environ.copy()
    env.update(R2_TEST_COGNITIVE=str(int(enabled)), R2_TEST_SANITIZERS=str(int(sanitize)))
    # Preserve the actual compiler output even if this build fails before
    # the executable transition matrix can start.
    with (base / (name + ".build.log")).open("x", encoding="utf-8") as log:
        subprocess.run([sys.executable, "-E", "-s", "-B", "-c",
                        "import sys; from pathlib import Path; "
                        "import r2_offline_conversation_integration as f; "
                        "f.compile_core(Path(sys.argv[1]), source_root=Path(sys.argv[2]), "
                        "accelerate_reflection=False, prepared_layout=bool(int(sys.argv[3])), single_layout=bool(int(sys.argv[4])))",
                        str(base), str(source), str(int(prepared_layout)), str(int(single_layout))],
                       cwd=Path(fixture.__file__).parent, env=env, check=True,
                       timeout=180, stdout=log, stderr=subprocess.STDOUT)
    binary = base / name
    (base / "r2-offline-conversation").rename(binary)
    (base / "workspace").rmdir()  # refuse to remove nonempty stores
    print(f"BUILD {name} sha256={hashlib.sha256(binary.read_bytes()).hexdigest()}", flush=True)
    return binary


def native_snapshot(workspace: Path) -> tuple[dict[int, tuple], bytes | None]:
    with closing(ro(workspace / "R2" / "r2_memory.db")) as db:
        rows = db.execute(
            "SELECT e.id,e.category,e.event_type,e.source,c.user_text,c.assistant_text "
            "FROM r2_log_events e JOIN r2_log_conversations c ON c.event_id=e.id ORDER BY e.id"
        ).fetchall()
        generation = None
        if db.execute("SELECT 1 FROM sqlite_schema WHERE name='r2_ci_store_identity'").fetchone():
            identities = db.execute("SELECT id,generation FROM r2_ci_store_identity").fetchall()
            assert len(identities) == 1 and identities[0][0] == 1
            generation = identities[0][1]
            assert isinstance(generation, bytes) and len(generation) == 16 and any(generation)
        assert len(rows) == len({row[0] for row in rows})
        return {row[0]: row[1:] for row in rows}, generation


def store_snapshot(workspace: Path, *, prepared_layout: bool = False, single_layout: bool = False) -> dict[str, tuple]:
    stores = {}
    for owner, query in OWNERS.items():
        path = workspace / ("cognitive-single/roles.db" if single_layout else
                            "cognitive-prepared/episodic.db" if prepared_layout and owner == "index"
                            else f"cognitive-{owner}.db")
        if not path.exists():
            continue
        with closing(ro(path)) as db:
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
            app = db.execute("PRAGMA application_id").fetchone()[0]
            identity = db.execute(query).fetchall()
            assert app and len(identity) == 1
            assert all(isinstance(value, bytes) and len(value) == 16 and any(value)
                       for value in identity[0])
            if single_layout:
                from r2_cognitive_single_file import APPLICATION_ID, ROLE_IDS
                assert app == APPLICATION_ID
                assert db.execute("SELECT application_id FROM r2_ci_layout_roles_v1 WHERE role=?", (owner,)).fetchall() == [(ROLE_IDS[owner],)]
                app = ROLE_IDS[owner]  # logical role ID, physical ID checked separately
            stores[owner] = (app, *identity[0])
    return stores


def durable_history(workspace: Path, *, prepared_layout: bool = False, single_layout: bool = False) -> dict[str, set[tuple]]:
    """Retain immutable operation identities and terminal acknowledgments.
    Pending jobs may legitimately progress; their original inputs may not
    be replaced. This small acceptance fixture is not a runtime scan."""
    tables = {
        "workspace": {},
        "queue": {
            "job_inputs": "SELECT id,generation,owner,native_id,revision,digest,observation,method FROM ci_job",
            "terminal_jobs": "SELECT id,state,episode FROM ci_job WHERE state IN (4,5)",
        },
        "index": {
            "turn_receipts": "SELECT generation,owner,native_id,revision,digest,method,episode FROM ci_turn_receipt",
            "turn_anchors": (
                "SELECT t.generation,t.owner,t.native_id,t.revision,t.digest,t.method,t.episode,"
                "e.anchor_ref,r.generation,r.owner,r.native_id,m.role FROM ci_turn_receipt t "
                "JOIN ci_episode e ON e.id=t.episode AND e.kind='conversation_turn' "
                "JOIN ci_ref r ON r.id=e.anchor_ref JOIN ci_member m ON m.episode_id=e.id "
                "AND m.ref_id=e.anchor_ref AND m.role=1"
            ),
        },
    }
    history: dict[str, set[tuple]] = {}
    locations = [(owner, workspace / f"cognitive-{owner}.db", queries, True)
                 for owner, queries in tables.items()]
    if prepared_layout:
        locations = locations[:2] + [
            ("index", workspace / "cognitive-prepared/episodic.db", tables["index"], False),
            ("index", workspace / "cognitive-prepared/knowledge.db", {}, True),
        ]
    if single_layout:
        locations = [(owner, workspace / "cognitive-single/roles.db", queries, True)
                     for owner, queries in tables.items()]
    for owner, path, queries, semantic in locations:
        if not path.exists():
            if prepared_layout or single_layout:
                raise ValueError(f"missing experimental history owner: {path}")
            continue
        with closing(ro(path)) as db, db:
            db.execute("BEGIN")
            for name, sql in queries.items():
                history[name] = set(db.execute(sql).fetchall())
            if semantic:
                history.update(extended_history(db, owner, single_layout=single_layout))
                history.update(classification_history(db, owner))
    verify_classification_history(history)
    if not history.get("extended_applied_keys", set()) <= history.get("extended_result_keys", set()):
        raise AssertionError("Applied extended decision lost its exact destination result")
    if "turn_receipts" in history:
        assert history["turn_receipts"] == {row[:7] for row in history["turn_anchors"]}
        for row in history["turn_anchors"]:
            assert row[:3] == row[8:11] and row[11] == 1
    return history


def store_bytes(workspace: Path) -> dict[str, str]:
    # After normal shutdown, a disabled executable must not modify the
    # already existing derived files. Include any surviving WAL/SHM.
    paths = [*workspace.glob("cognitive-*.db*"),
             *(workspace / "R2").glob(".r2-cognitive-set-v1*")]
    return {str(p.relative_to(workspace)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(paths) if p.is_file()}


def await_condition(process, log: Path, predicate, timeout: int = 45, *, poll_interval: float = 0.05) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline and process.poll() is None:
        if predicate():
            return
        time.sleep(poll_interval)
    raise AssertionError(f"Runtime condition failed (exit={process.poll()}):\n"
                         + log.read_text(errors="replace")[-12000:])


def turn_processed(workspace: Path, marker: str, *, prepared_layout: bool = False, single_layout: bool = False) -> bool:
    """Require the turn's feed watermark and ACK for its latest observed revision."""
    native = workspace / "R2" / "r2_memory.db"
    queue = workspace / ("cognitive-single/roles.db" if single_layout else "cognitive-queue.db")
    index = workspace / ("cognitive-single/roles.db" if single_layout else "cognitive-prepared/episodic.db" if prepared_layout else "cognitive-index.db")
    if not all(path.is_file() for path in (native, queue, index)):
        return False
    try:
        with closing(ro(native)) as db:
            rows = db.execute(
                "SELECT c.event_id,i.generation FROM r2_log_conversations c "
                "CROSS JOIN r2_ci_store_identity i WHERE i.id=1 "
                "AND c.user_text=? AND c.assistant_text=?", (marker, fixture.REPLY)
            ).fetchall()
        if not rows:
            return False  # the foreground result may precede its durable write
        assert len(rows) == 1
        native_id, generation = rows[0]
        assert native_id > 0 and isinstance(generation, bytes) and len(generation) == 16
        with closing(ro(queue)) as db:
            token, target = db.execute("SELECT token,target FROM ci_queue_meta WHERE id=1").fetchone()
            jobs = db.execute(
                "SELECT revision,digest,episode,observation FROM ci_job "
                "WHERE generation=? AND owner=2 AND native_id=? AND method=1 AND state=5",
                (generation, native_id),
            ).fetchall()
        if not jobs:
            return False
        with closing(ro(index)) as db, db:
            # Use one index snapshot, not independent observations of a
            # changing feed pointer and destination receipt.
            db.execute("BEGIN")
            bound = db.execute("SELECT token FROM ci_consolidation_meta WHERE id=1").fetchone()
            if bound != (target,):
                raise AssertionError("Queue target identity changed")
            cursor = db.execute(
                "SELECT s.generation,s.after_id,s.through_id FROM ci_turn_feed f "
                "JOIN ci_turn_scan s ON s.id=f.scan_id "
                "JOIN ci_turn_scan_queue q ON q.scan_id=s.id AND q.queue=f.queue "
                "WHERE f.queue=?", (token,)
            ).fetchone()
            if not cursor or cursor[0] != generation or not native_id <= cursor[1] <= cursor[2]:
                return False
            for revision, digest, episode, observation in jobs:
                assert revision > 0 and len(digest) == 32 and episode > 0 and observation >= revision
                if db.execute(
                    "SELECT 1 FROM ci_turn_receipt t JOIN ci_episode e ON e.id=t.episode "
                    "JOIN ci_ref r ON r.id=e.anchor_ref "
                    "JOIN ci_member m ON m.episode_id=e.id AND m.ref_id=r.id AND m.role=1 "
                    "JOIN ci_source_revision s ON s.generation=t.generation AND s.owner=t.owner "
                    "AND s.native_id=t.native_id AND s.revision=t.revision AND s.digest=t.digest "
                    "WHERE t.generation=? AND t.owner=2 AND t.native_id=? "
                    "AND t.revision=? AND t.digest=? AND t.method=1 AND t.episode=? "
                    "AND s.status=1 AND s.known=1 AND s.observation>=? "
                    "AND e.kind='conversation_turn' AND r.generation=t.generation "
                    "AND r.owner=t.owner AND r.native_id=t.native_id",
                    (generation, native_id, revision, digest, episode, observation),
                ).fetchone():
                    return True
        return False
    except sqlite3.OperationalError as error:
        # Initialization or a transient lock may delay the read; any
        # other SQL error (including an unexpected column) is a failure.
        if "no such table" in str(error) or "locked" in str(error):
            return False
        raise


def seed_legacy_diary(workspace: Path) -> None:
    home = workspace / "R2"
    home.mkdir()
    with closing(sqlite3.connect(home / "r2_memory.db")) as db, db:
        db.execute("CREATE TABLE diary_entries(id INTEGER PRIMARY KEY, entry TEXT, created_at TEXT)")
        db.execute("INSERT INTO diary_entries VALUES(?,?,?)", LEGACY_DIARY)


def native_owner_history(workspace: Path) -> dict[str, set[tuple]]:
    """Retain original native diary/action identities, not pending flags."""
    with closing(ro(workspace / "R2" / "r2_memory.db")) as db, db:
        db.execute("BEGIN")
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not db.execute("PRAGMA foreign_key_check").fetchall()
        structured = set()
        if db.execute("SELECT 1 FROM main.sqlite_schema WHERE type='table' "
                      "AND name='r2_log_structured_revisions'").fetchone():
            structured = set(db.execute(
                "SELECT event_id,record_key,item_type,status,description,next_action,evidence,confidence "
                "FROM r2_log_structured_revisions"))
        return {
            "native_structured_revisions": structured,
            "native_diaries": set(db.execute("SELECT id,entry,created_at FROM diary_entries")),
            "native_diary_links": set(db.execute(
                "SELECT diary_entry_id,log_event_id,relationship FROM r2_diary_entry_links "
                "WHERE log_event_id>0")),
            "native_reflections": set(db.execute(
                "SELECT l.diary_entry_id,e.id,e.category,e.event_type,e.source "
                "FROM r2_sensory_journal_reflection_links l JOIN r2_log_events e ON e.id=l.event_id")),
            "native_writes": set(db.execute(
                "SELECT id,category,event_type,source,summary,details FROM r2_log_events "
                "WHERE event_type='write_succeeded'")),
        }


def native_owner_case(name: str) -> tuple[str, str, str, str]:
    return (
        "Compatibility fixture write original content " + name,
        f"compatibility-{name}.txt",
        f"Original native action content for {name}.\n",
        "Compatibility fixture reflection on the original evidence " + name + ".",
    )


def owner_write_processed(workspace: Path, case: tuple[str, str, str, str]) -> bool:
    request, filename, content, _ = case
    path = workspace / filename
    if not path.is_file() or path.read_bytes() != content.encode("utf-8"):
        return False
    with closing(ro(workspace / "R2" / "r2_memory.db")) as db, db:
        db.execute("BEGIN")
        rows = db.execute("SELECT assistant_text FROM r2_log_conversations WHERE user_text=?",
                          (request,)).fetchall()
        writes = db.execute(
            "SELECT category,source,details FROM r2_log_events WHERE event_type='write_succeeded' "
            "AND summary=?", (f"write_succeeded: {path.resolve()} (success)",)).fetchall()
        assert len(rows) <= 1 and len(writes) <= 1
        return rows == [(fixture.REPLY,)] and writes == [
            ("filesystem", "filesystem", "Workspace write completed.")]


def owner_model_trace(case: tuple[str, str, str, str], requests=None) -> tuple[dict, dict]:
    """One foreground proposal and one answer with the exact current write result."""
    request, filename, content, _ = case
    if requests is None:
        with fixture.LocalOllama.lock:
            requests = tuple(fixture.LocalOllama.requests)
    matched = []
    phases: list[list[str]] = []
    for payload in requests:
        messages = payload["messages"]
        if not messages or not messages[0]["content"].startswith(fixture.CONVERSATION_POLICIES):
            continue
        current = max((i for i, message in enumerate(messages) if message["role"] == "user"), default=-1)
        if current < 0 or messages[current]["content"] != request:
            continue
        matched.append(payload)
        phases.append([message["content"] for message in messages[current + 1:]
                       if message["role"] == "tool"])
    assert len(phases) == 2 and not phases[0], (request, phases)
    assert len(phases[1]) == 1 and fixture.compatibility_write_result_matches(
        phases[1][0], filename, content), (request, phases)
    return matched[0], matched[1]


def owner_diary_processed(workspace: Path, case: tuple[str, str, str, str]) -> bool:
    entry = case[3]
    with closing(ro(workspace / "R2" / "r2_memory.db")) as db, db:
        db.execute("BEGIN")
        diaries = db.execute("SELECT id FROM diary_entries WHERE entry=?", (entry,)).fetchall()
        assert len(diaries) <= 1
        links = db.execute(
            "SELECT e.category,e.source,e.details FROM diary_entries d "
            "JOIN r2_sensory_journal_reflection_links l ON l.diary_entry_id=d.id "
            "JOIN r2_log_events e ON e.id=l.event_id "
            "WHERE d.entry=? AND e.event_type='reflection_completed'", (entry,)).fetchall()
        assert len(links) <= 1
        return len(diaries) == 1 and links == [("thinking", "internal_thinking", entry)]


def owner_action_receipt(workspace, case, previous=None):
    """Read the exact stopped physical action and its native turn/Diary witness."""
    from r2_cognitive_installed_native_seed import qualifying_native_receipt

    request, filename, content, entry = case
    action = workspace / filename
    identity = regular_identity(action, nonempty=True)
    native = qualifying_native_receipt(workspace / "R2/r2_memory.db", action,
        request=request, response=fixture.REPLY, content=content, entry=entry,
        original_path=str(action.resolve()))
    if regular_identity(action, nonempty=True) != identity:
        raise ValueError("compatibility action identity changed during readback")
    observed = {"filename": filename, "identity": identity, "native": native}
    if previous is not None and observed != previous:
        raise ValueError(f"prior compatibility action or linked native evidence changed: {filename}")
    return observed


def run_case(binary: Path, workspace: Path, url: str, marker: str, opted_in: bool,
             expect_attached: bool, log: Path, progress_timeout: int,
             owner_case: tuple[str, str, str, str] | None = None,
             *, prepared_layout: bool = False, single_layout: bool = False, pending_ids=(),
             owner_before_marker: bool = False, completion_predicate=None,
             expect_preparation_refusal: bool = False) -> None:
    if expect_preparation_refusal and (not opted_in or expect_attached or prepared_layout or single_layout):
        raise ValueError("derived refusal requires explicitly enabled original-layout startup without attachment")
    if owner_before_marker and owner_case is None:
        raise ValueError("owner-first run requires an owner case")
    if pending_ids and not expect_attached:
        raise ValueError("pending receipt check requires an attached owner")
    if prepared_layout and single_layout:
        raise ValueError("fixture layouts are mutually exclusive")
    if (prepared_layout or single_layout) and not (opted_in and expect_attached):
        raise ValueError("prepared fixture requires explicitly enabled attachment")
    previous = os.environ.get("R2_TEST_COGNITIVE")
    try:
        os.environ["R2_TEST_COGNITIVE"] = str(int(opted_in))
        env = fixture.runtime_environment(workspace, url, CONTEXT)
    finally:
        if previous is None:
            os.environ.pop("R2_TEST_COGNITIVE", None)
        else:
            os.environ["R2_TEST_COGNITIVE"] = previous
    if prepared_layout or single_layout:
        for key in ("WORKSPACE", "QUEUE", "INDEX"):
            env.pop("R2_COGNITIVE_" + key, None)
    if prepared_layout:
        env["R2_TEST_PREPARED_LAYOUT"] = "1"
    if single_layout:
        env["R2_TEST_SINGLE_LAYOUT"] = "1"
    with log.open("w", encoding="utf-8") as output:
        process = subprocess.Popen([str(binary)], cwd=workspace, env=env, stdin=subprocess.PIPE,
                                   stdout=output, stderr=subprocess.STDOUT, text=True)
        try:
            assert process.stdin is not None
            await_condition(process, log, lambda: "R2-3PO ONLINE" in log.read_text(errors="replace"))
            def run_owner():
                process.stdin.write("talk " + owner_case[0] + "\n")
                process.stdin.flush()
                await_condition(process, log, lambda: owner_write_processed(workspace, owner_case), progress_timeout)
                process.stdin.write("diary\n")
                process.stdin.flush()
                await_condition(process, log, lambda: owner_diary_processed(workspace, owner_case)
                                and "Diary operation completed." in log.read_text(errors="replace"),
                                progress_timeout)
            if owner_before_marker:
                run_owner()
            visible_reply = "R2-3PO: " + fixture.REPLY
            previous_replies = log.read_text(errors="replace").count(visible_reply)
            process.stdin.write("talk " + marker + "\n")
            process.stdin.flush()
            await_condition(process, log, lambda: log.read_text(errors="replace").count(visible_reply) > previous_replies)
            if expect_attached:
                await_condition(process, log, lambda: turn_processed(workspace, marker, prepared_layout=prepared_layout, single_layout=single_layout), progress_timeout)
            if owner_case and not owner_before_marker:
                run_owner()
            if owner_case and expect_attached:
                # Native file/Diary success alone does not establish the
                # current action turn's recurrent publication and ACK.
                await_condition(process, log, lambda: turn_processed(
                    workspace, owner_case[0], prepared_layout=prepared_layout,
                    single_layout=single_layout), progress_timeout)
            if pending_ids:
                from r2_cognitive_workload_progress import progress
                await_condition(process, log, lambda: not progress(
                    workspace, {"pending": set(pending_ids)}, prepared_layout=prepared_layout,
                    single_layout=single_layout
                )["cohorts"]["pending"]["remaining"], progress_timeout, poll_interval=.5)
            if completion_predicate is not None:
                await_condition(process, log, completion_predicate, progress_timeout, poll_interval=.5)
            process.stdin.write("exit\n")
            process.stdin.flush()
            assert process.wait(timeout=30) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            if process.stdin is not None:
                process.stdin.close()
    text = log.read_text(errors="replace")
    assert "[R2-3PO shut down.]" in text, text[-12000:]
    assert ("Recurrent storage coordinator attached" in text) == expect_attached
    assert "Reasoning activation failed" not in text
    if expect_preparation_refusal:
        # R2_CI_PREPARE_PREFLIGHT == 2; unrelated startup errors cannot pass.
        assert text.count("Derived store preparation failed (stage 2). Original scheduler remains available.") == 1
    else:
        assert "Derived store preparation failed" not in text
    if prepared_layout:
        assert "[R2 Prepared Scheduler]" in text
        assert "Prepared fixture close failed" not in text
    if single_layout:
        assert "[R2 Single Scheduler]" in text
        assert "Single fixture close failed" not in text


def migration_closure(base, workspace, binaries, url, progress_timeout, *, source_root=None,
                      fresh_installations=None, partial_initializations=None, legacy_duplicates=(),
                      action_files=()):
    """Continue actual G01/G02 acceptance from the successful candidate installation."""
    from r2_cognitive_migration_closure import run_closure

    def environment(directory, enabled):
        previous = os.environ.get("R2_TEST_COGNITIVE")
        try:
            os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
            return fixture.runtime_environment(directory, url, CONTEXT)
        finally:
            if previous is None:
                os.environ.pop("R2_TEST_COGNITIVE", None)
            else:
                os.environ["R2_TEST_COGNITIVE"] = previous

    def recover(mode, directory, case):
        rows, generation = native_snapshot(directory)
        installation = native_installation_receipt(directory)
        conversations = native_conversation_receipt(directory)
        require_complete_archive(conversations, rows, "native-refusal/baseline")
        owner_history = native_owner_history(directory)
        history = durable_history(directory)
        stores = store_snapshot(directory)
        derived_bytes = store_bytes(directory)
        marker = "Compatibility fixture recovered original native installation " + mode
        attached = mode == "new-on"
        run_case(binaries[mode], directory, url, marker, True, attached,
                 case / "recovery.log", progress_timeout)
        if not attached:
            assert store_bytes(directory) == derived_bytes
        after, current_generation = native_snapshot(directory)
        assert generation == current_generation
        assert all(after.get(key) == value for key, value in rows.items())
        new = [key for key, row in after.items() if row[-2:] == (marker, fixture.REPLY)]
        assert len(new) == 1 and set(new) == set(after) - set(rows)
        if attached:
            assert turn_processed(directory, marker)
        assert store_snapshot(directory) == stores
        preserve_history(history, durable_history(directory), "native-refusal/recovery")
        preserve_history(owner_history, native_owner_history(directory), "native-refusal/native-owners")
        current_installation = native_installation_receipt(directory)
        preserve_native_installation(installation, current_installation, "native-refusal/recovery")
        current_conversations = native_conversation_receipt(directory)
        require_complete_archive(current_conversations, after, "native-refusal/recovery")
        preserve_conversation_receipt(conversations, current_conversations, "native-refusal/recovery")
        current_receipt = migrated_history_receipt(
            directory, set(), set(), generation, durable_history(directory), current=set(new)) if attached else None
        return {"mode": mode, "native_event": new[0], "attached": attached,
                "native_installation": current_installation, "current_foreground": current_receipt}

    def capture_derived(directory):
        snapshot = native_snapshot(directory)
        conversations = native_conversation_receipt(directory)
        require_complete_archive(conversations, snapshot[0], "derived-refusal/baseline")
        return {"stores": store_snapshot(directory), "history": durable_history(directory),
                "rows": snapshot, "installation": native_installation_receipt(directory),
                "conversations": conversations,
                "owner_history": native_owner_history(directory)}

    def exercise_derived(label, binary, opted, directory, case, baseline):
        marker = "Compatibility fixture native turn during " + case.name
        owner_case = native_owner_case(case.name)
        request, filename, content, entry = owner_case
        fixture.LocalOllama.compatibility_writes = {request: (filename, content)}
        fixture.LocalOllama.compatibility_diary_entry = entry
        try:
            run_case(binaries[binary], directory, url, marker, opted, False,
                     case / "native-only.log", progress_timeout, owner_case,
                     expect_preparation_refusal=(label == "enabled-refusal"))
        finally:
            fixture.LocalOllama.compatibility_writes = {}
            fixture.LocalOllama.compatibility_diary_entry = None
        old_rows, generation = baseline["rows"]
        rows, current_generation = native_snapshot(directory)
        assert generation is not None and generation == current_generation
        assert all(rows.get(key) == value for key, value in old_rows.items())
        pending = set(rows) - set(old_rows)
        matching = [key for key in pending if rows[key][-2:] == (marker, fixture.REPLY)]
        action = [key for key in pending if rows[key][-2:] == (request, fixture.REPLY)]
        assert len(matching) == len(action) == 1 and pending == {matching[0], action[0]} and matching[0] != action[0]
        owner_model_trace(owner_case)
        assert owner_write_processed(directory, owner_case) and owner_diary_processed(directory, owner_case)
        preserve_history(baseline["owner_history"], native_owner_history(directory), case.name)
        installation = native_installation_receipt(directory)
        preserve_native_installation(baseline["installation"], installation, case.name)
        conversations = native_conversation_receipt(directory)
        require_complete_archive(conversations, rows, case.name)
        preserve_conversation_receipt(baseline["conversations"], conversations, case.name)
        action_receipt = owner_action_receipt(directory, owner_case)
        assert action_receipt["native"]["turn"][0] == action[0]
        return {"pending_ids": sorted(pending), "native_event": matching[0],
                "action_event": action[0], "native_installation": installation,
                "owner_action": action_receipt}

    def reconcile_derived(directory, case, baseline, native):
        assert store_snapshot(directory) == baseline["stores"]
        preserve_history(baseline["history"], durable_history(directory), case.name + "/restored")
        rows, generation = native_snapshot(directory)
        installation = native_installation_receipt(directory)
        conversations = native_conversation_receipt(directory)
        require_complete_archive(conversations, rows, case.name + "/restored")
        owners = native_owner_history(directory)
        pending = set(native["pending_ids"])
        assert pending == set(rows) - set(baseline["rows"][0])
        marker = "Compatibility fixture reconciliation after " + case.name
        run_case(binaries["new-on"], directory, url, marker, True, True,
                 case / "reconciliation.log", progress_timeout, pending_ids=pending)
        after, current_generation = native_snapshot(directory)
        assert generation == current_generation
        assert all(after.get(key) == value for key, value in rows.items())
        new = [key for key in set(after) - set(rows) if after[key][-2:] == (marker, fixture.REPLY)]
        assert len(new) == 1 and set(new) == set(after) - set(rows) and turn_processed(directory, marker)
        assert store_snapshot(directory) == baseline["stores"]
        history = durable_history(directory)
        preserve_history(baseline["history"], history, case.name + "/reconciled")
        preserve_history(owners, native_owner_history(directory), case.name + "/native-owners")
        assert owner_write_processed(directory, native_owner_case(case.name))
        assert owner_diary_processed(directory, native_owner_case(case.name))
        action_receipt = owner_action_receipt(directory, native_owner_case(case.name), native["owner_action"])
        current_installation = native_installation_receipt(directory)
        preserve_native_installation(installation, current_installation, case.name)
        current_conversations = native_conversation_receipt(directory)
        require_complete_archive(current_conversations, after, case.name + "/reconciled")
        preserve_conversation_receipt(conversations, current_conversations, case.name)
        return {"native_event": new[0], "native_installation": current_installation,
                "owner_action": action_receipt,
                "migration_history": migrated_history_receipt(
                    directory, pending, set(), generation, history, current=set(new))}

    return run_closure(base, workspace, binaries, environment, recover, source_root=source_root,
                       derived_callbacks=(capture_derived, exercise_derived, reconcile_derived),
                       fresh_installations=fresh_installations, partial_initializations=partial_initializations,
                       legacy_duplicates=legacy_duplicates, action_files=action_files)


def legacy_duplicate_history(binary, workspace, url, base, progress_timeout):
    """Use the actual disabled legacy executable to create equal dialogue twice."""
    marker = "Compatibility fixture repeated legacy observation."
    rows, generation = native_snapshot(workspace)
    conversations = native_conversation_receipt(workspace)
    require_complete_archive(conversations, rows, "legacy-duplicate/baseline")
    original_derived = store_bytes(workspace)
    created = []
    for ordinal in (1, 2):
        run_case(binary, workspace, url, marker, True, False,
                 base / f"legacy-duplicate-{ordinal}.log", progress_timeout)
        after, current_generation = native_snapshot(workspace)
        assert generation == current_generation
        assert all(after.get(key) == value for key, value in rows.items())
        new = set(after) - set(rows)
        assert len(new) == 1
        event, = new
        assert after[event][-2:] == (marker, fixture.REPLY)
        current = native_conversation_receipt(workspace)
        require_complete_archive(current, after, "legacy duplicate")
        preserve_conversation_receipt(conversations, current, "legacy duplicate")
        assert store_bytes(workspace) == original_derived
        created.append(event)
        rows, conversations = after, current
    assert created[0] != created[1]
    assert rows[created[0]] == rows[created[1]]
    return set(created)


def migrated_history_receipt(workspace, pending, duplicates, generation, history, *, current=()):
    """Verify each current native revision has its own exact acknowledged output."""
    from r2_cognitive_workload_progress import progress
    cohorts = {"disabled_history": set(pending), "legacy_duplicates": set(duplicates)}
    if current:
        cohorts["current_foreground"] = set(current)
        assert not (set(current) & (set(pending) | set(duplicates)))
    observed = progress(workspace, cohorts, trace_cohorts=tuple(cohorts))
    assert all(not result["remaining"] for result in observed["cohorts"].values())
    events = set().union(*cohorts.values())
    # The current revision/digest, not a stale result from a prior revision,
    # must bind to a distinct original anchored conversation episode.
    receipts = {}
    for event in sorted(events):
        stage = observed["event_stages"][event]
        assert stage and stage["admitted"] and stage["published"] and stage["acknowledged"]
        exact = [row[6] for row in history["turn_receipts"]
                 if row[:6] == (generation, 2, event, stage["revision"],
                                bytes.fromhex(stage["digest"]), 1)]
        assert len(exact) == 1, event
        receipts[event] = exact[0]
    assert len(set(receipts.values())) == len(receipts), "Native event identities collapsed"
    return {"disabled_history": sorted(pending), "legacy_duplicates": sorted(duplicates),
            **({"current_foreground": sorted(current)} if current else {}),
            "current_episodes": receipts, "progress": observed}


def fresh_installation_matrix(base, workspace, binaries, url, progress_timeout):
    from r2_cognitive_migration_closure import fresh_plan, run_fresh_installations
    from r2_cognitive_workload_progress import progress

    def exercise(label, binary, opted, attached, directory, case):
        installation = conversations = generation = None
        rows, stores, history, owners = {}, {}, {}, {}
        completed_owner_cases = []
        owner_receipts = {}
        witness = None
        receipts = []
        for phase in ("first", "restart"):
            stage = "fresh-" + label + "-" + phase
            owner = native_owner_case(stage)
            request, filename, content, entry = owner
            marker = "Compatibility fixture " + stage
            derived_before = store_bytes(directory)
            with fixture.LocalOllama.lock:
                fixture.LocalOllama.compatibility_writes = {request: (filename, content)}
                fixture.LocalOllama.compatibility_diary_entry = entry
            def complete():
                current, _ = native_snapshot(directory)
                return not progress(directory, {"fresh": set(current)})["cohorts"]["fresh"]["remaining"]
            try:
                run_case(binaries[binary], directory, url, marker, opted, attached,
                         case / (phase + ".log"), progress_timeout, owner_case=owner,
                         owner_before_marker=True, pending_ids=set(rows) if attached else (),
                         completion_predicate=complete if attached else None)
            finally:
                with fixture.LocalOllama.lock:
                    fixture.LocalOllama.compatibility_writes = {}
                    fixture.LocalOllama.compatibility_diary_entry = None
            if not attached:
                assert store_bytes(directory) == derived_before == {}
            current_installation = native_installation_receipt(directory)
            preserve_native_installation(installation, current_installation, stage)
            current_conversations = native_conversation_receipt(directory)
            preserve_conversation_receipt(conversations, current_conversations, stage)
            current, current_generation = native_snapshot(directory)
            require_complete_archive(current_conversations, current, stage)
            assert all(current.get(key) == value for key, value in rows.items())
            if generation is not None:
                assert current_generation == generation
            new_events = set(current) - set(rows)
            assert len(new_events) == 2
            assert {current[key][-2:] for key in new_events} == {
                (marker, fixture.REPLY), (request, fixture.REPLY)}
            current_stores = store_snapshot(directory)
            assert set(current_stores) == (set(OWNERS) if attached else set())
            assert all(current_stores.get(role) == value for role, value in stores.items())
            current_history = durable_history(directory)
            preserve_history(history, current_history, stage)
            if attached:
                assert current_generation is not None and turn_processed(directory, marker)
                assert current_stores["queue"][2] == current_stores["index"][1]
                receipt = migrated_history_receipt(directory, set(current), set(), current_generation,
                                                   current_history)
            else:
                receipt = None
            marker_path = directory / "R2" / ".r2-cognitive-set-v1"
            if marker_path.exists():
                observed = marker_path.read_bytes()
                assert attached and len(observed) == 72 and observed[:8] == b"R2CISET1"
                assert observed[8:24] == current_stores["workspace"][1]
                assert observed[24:40] == current_stores["queue"][1]
                assert observed[40:56] == current_stores["index"][1]
                with closing(ro(directory / "cognitive-index.db")) as db:
                    assert db.execute("SELECT token FROM ci_change_meta WHERE id=1").fetchall() == [(observed[56:72],)]
                assert witness is None or witness == observed
                witness = observed
            else:
                assert witness is None and not (attached and binary == "new-on")
            owner_model_trace(owner)
            completed_owner_cases.append(owner)
            owner_receipts[owner] = owner_action_receipt(directory, owner)
            current_owners = native_owner_history(directory)
            preserve_history(owners, current_owners, stage)
            for original in completed_owner_cases:
                assert owner_write_processed(directory, original)
                assert owner_diary_processed(directory, original)
                owner_action_receipt(directory, original, owner_receipts[original])
            receipts.append({"phase": phase, "native_installation": current_installation,
                             "native_conversations": current_conversations,
                             "new_events": sorted(new_events), "cognitive_receipt": receipt,
                             "owner_actions": list(owner_receipts.values()),
                             "witness": witness.hex() if witness else None})
            installation, conversations, rows, generation = (
                current_installation, current_conversations, current, current_generation)
            stores, history, owners = current_stores, current_history, current_owners
        return {"build": binary, "opted_in": opted, "attached": attached, "phases": receipts}

    count = run_fresh_installations(base, workspace, exercise)
    assert count == len(fresh_plan())
    return {"installations": count, "executable_starts": 2 * count,
            "scope": "independent empty-directory first install and same-file restart"}


def partial_initialization_matrix(base, workspace, binaries, url, progress_timeout, source_root, sanitize):
    from r2_cognitive_migration_closure import (run_partial_initializations,
        partial_initialization_plan, derived_images, WITNESS)

    # Build the seed with the candidate's actual initializer headers. Keep
    # this separate from the original core executable and its receipt.
    source_root = Path(source_root)
    seed = base.parent / "partial-initialization-seed"
    from r2_cognitive_pending_compatibility import compile_fixture
    compile_fixture(source_root / "tests/cognitive_partial_install_runtime.c", source_root,
                    seed, sanitize, log=base.parent / "partial-initialization-build.log")

    def exercise(roles, directory, case):
        label = "-".join(roles)
        before = "Compatibility fixture pre-enrollment " + label
        run_case(binaries["new-off"], directory, url, before, True, False,
                 case / "native.log", progress_timeout)
        assert not derived_images(directory)
        installation = native_installation_receipt(directory)
        conversations = native_conversation_receipt(directory)
        rows, generation = native_snapshot(directory)
        require_complete_archive(conversations, rows, label + "/pre-enrollment")
        assert len(rows) == 1 and next(iter(rows.values()))[-2:] == (before, fixture.REPLY)
        owners = native_owner_history(directory)
        paths = [directory / f"cognitive-{role}.db" for role in ("workspace", "queue", "index")]
        seeded = subprocess.run([str(seed), str(len(roles)), *(str(path) for path in paths)],
                                text=True, capture_output=True, timeout=90)
        (case / "seed.stdout").write_text(seeded.stdout, encoding="utf-8")
        (case / "seed.stderr").write_text(seeded.stderr, encoding="utf-8")
        seeded.check_returncode()
        assert seeded.stdout.strip() == f"prepared unpublished persistent roles={len(roles)}"
        originals = derived_images(directory)
        assert set(originals) == {f"Cognitive/{role}.db" for role in roles}
        stores = store_snapshot(directory)
        assert set(stores) == set(roles)
        def preserved_seed():
            current = derived_images(directory)
            for name, record in originals.items():
                assert (current[name]["device"], current[name]["inode"]) == (record["device"], record["inode"])
            observed = store_snapshot(directory)
            assert all(observed[role] == identity for role, identity in stores.items())
        markers = []
        receipts = []
        owner_receipts = {}
        for phase in ("attach", "restart"):
            marker = "Compatibility fixture partial " + label + " " + phase
            markers.append(marker)
            owner = native_owner_case("partial-" + label + "-" + phase)
            request, filename, content, entry = owner
            with fixture.LocalOllama.lock:
                fixture.LocalOllama.compatibility_writes = {request: (filename, content)}
                fixture.LocalOllama.compatibility_diary_entry = entry
            try:
                run_case(binaries["new-on"], directory, url, marker, True, True,
                         case / (phase + ".log"), progress_timeout, owner_case=owner,
                         owner_before_marker=True, pending_ids=set(rows),
                         completion_predicate=lambda: turn_processed(directory, request))
            finally:
                with fixture.LocalOllama.lock:
                    fixture.LocalOllama.compatibility_writes = {}
                    fixture.LocalOllama.compatibility_diary_entry = None
            preserved_seed()
            attached = store_snapshot(directory)
            assert set(attached) == set(OWNERS)
            assert attached["queue"][2] == attached["index"][1]
            current_witness = (directory / "R2" / WITNESS).read_bytes()
            assert len(current_witness) == 72 and current_witness[:8] == b"R2CISET1"
            assert current_witness[8:24] == attached["workspace"][1]
            assert current_witness[24:40] == attached["queue"][1]
            assert current_witness[40:56] == attached["index"][1]
            with closing(ro(directory / "cognitive-index.db")) as db:
                assert db.execute("SELECT token FROM ci_change_meta WHERE id=1").fetchall() == [(current_witness[56:72],)]
            current_installation = native_installation_receipt(directory)
            preserve_native_installation(installation, current_installation, label + "/" + phase)
            current_conversations = native_conversation_receipt(directory)
            preserve_conversation_receipt(conversations, current_conversations, label + "/" + phase)
            current_rows, current_generation = native_snapshot(directory)
            require_complete_archive(current_conversations, current_rows, label + "/" + phase)
            assert current_generation is not None and (generation is None or current_generation == generation)
            assert all(current_rows.get(key) == row for key, row in rows.items())
            new = set(current_rows) - set(rows)
            assert len(new) == 2 and {current_rows[key][-2:] for key in new} == {
                (request, fixture.REPLY), (marker, fixture.REPLY)}
            current_owners = native_owner_history(directory)
            preserve_history(owners, current_owners, label + "/" + phase)
            owner_model_trace(owner)
            assert owner_write_processed(directory, owner) and owner_diary_processed(directory, owner)
            owner_receipts[owner] = owner_action_receipt(directory, owner)
            for prior, prior_receipt in owner_receipts.items():
                owner_action_receipt(directory, prior, prior_receipt)
            history = durable_history(directory)
            if receipts:
                assert receipts[-1]["witness"] == current_witness.hex()
                assert receipts[-1]["stores"] == {role: [v if type(v) is int else v.hex() for v in values]
                                                  for role, values in attached.items()}
                preserve_history(previous_history, history, label + "/" + phase)
            receipt = migrated_history_receipt(directory, set(current_rows), set(), current_generation, history)
            receipts.append({"phase": phase, "witness": current_witness.hex(),
                "stores": {role: [v if type(v) is int else v.hex() for v in values] for role, values in attached.items()},
                "new_events": sorted(new), "native_installation": current_installation,
                "native_conversations": current_conversations, "migration_history": receipt,
                "owner_actions": list(owner_receipts.values())})
            installation, conversations, rows, generation, owners, previous_history = (
                current_installation, current_conversations, current_rows, current_generation, current_owners, history)
        return {"initial_roles": list(roles), "seeded_files": originals, "phases": receipts}

    count = run_partial_initializations(base, workspace, exercise)
    assert count == len(partial_initialization_plan())
    return {"installations": count, "executable_starts": count * 3,
            "seed_binary_sha256": hashlib.sha256(seed.read_bytes()).hexdigest(),
            "scope": "actual original initializer output before publication, original native host attach and restart"}


def matrix(base: Path, binaries: dict[str, Path], progress_timeout: int,
           native_owners: bool = False, *, close_migration=False, source_root=None, sanitize=False) -> dict | None:
    if not __debug__:
        raise RuntimeError("compatibility matrix requires Python assertions")
    workspace = base / "workspace"
    workspace.mkdir()
    owner_history: dict[str, set[tuple]] = {}
    owner_cases: list[tuple[str, str, str, str]] = []
    owner_receipts = {}
    legacy_memory_identity = None
    if native_owners:
        seed_legacy_diary(workspace)
        legacy_memory_identity = regular_identity(workspace / "R2" / "r2_memory.db", nonempty=True)
        owner_history = {"native_diaries": {LEGACY_DIARY}}
    # Also pass opt-in environment to a compile-disabled executable:
    # runtime flags must not secretly enable unavailable code.
    cases = (
        ("legacy-disabled", "old-off", True, False),
        ("legacy-enrolled", "old-on", True, True),
        ("upgrade", "new-on", True, True),
        ("runtime-disabled", "new-on", False, False),
        ("rollback", "old-on", True, True),
        ("compile-disabled", "new-off", True, False),
        ("old-compile-disabled", "old-off", True, False),
        ("reupgrade", "new-on", True, True),
    )
    old_rows: dict[int, tuple] = {}
    identity = None
    old_stores: dict[str, tuple] = {}
    old_history: dict[str, set[tuple]] = {}
    native_witness = None
    old_installation = None
    old_conversations = None
    evidence = base / "native-installation-evidence.jsonl"
    stage = "model-server-start"
    server = thread = None
    observer = None
    closure_result = None
    # Only explicit workbook migration closure expands the original eight
    # transitions with legacy duplicate history and disabled backlog checks.
    pending_disabled, legacy_duplicates = set(), set()
    try:
        if native_owners:
            with fixture.LocalOllama.lock:
                if fixture.LocalOllama.request_observer is not None:
                    raise RuntimeError("compatibility model observer already attached")
                observer = ModelObservation(fixture.CONVERSATION_OPENING)
                observer.set_phase("initial_process")
                fixture.LocalOllama.request_observer = observer
        server, thread = fixture.serve()
        url = f"http://127.0.0.1:{server.server_port}"
        for name, build_name, opted_in, attached in cases:
            stage = name
            before = store_bytes(workspace)
            marker = "Compatibility fixture original native report " + name
            owner_case = native_owner_case(name) if native_owners else None
            if owner_case:
                request, filename, content, entry = owner_case
                fixture.LocalOllama.compatibility_writes = {request: (filename, content)}
                fixture.LocalOllama.compatibility_diary_entry = entry
            try:
                run_case(binaries[build_name], workspace, url, marker, opted_in, attached,
                         base / (name + ".log"), progress_timeout, owner_case,
                         pending_ids=pending_disabled if close_migration and attached else ())
                if close_migration and name == "legacy-disabled":
                    legacy_duplicates = legacy_duplicate_history(
                        binaries[build_name], workspace, url, base, progress_timeout)
                    append_receipt(evidence, {"stage": "legacy-duplicate-history", "status": "created",
                                              "native_events": sorted(legacy_duplicates)})
            finally:
                fixture.LocalOllama.compatibility_writes = {}
                fixture.LocalOllama.compatibility_diary_entry = None
            installation = native_installation_receipt(workspace)
            if legacy_memory_identity is not None and installation["owners"]["r2_memory.db"]["identity"] != legacy_memory_identity:
                raise ValueError(f"{name}: original legacy memory file replaced")
            preserve_native_installation(old_installation, installation, name)
            conversations = native_conversation_receipt(workspace)
            preserve_conversation_receipt(old_conversations, conversations, name)
            rows, generation = native_snapshot(workspace)
            require_complete_archive(conversations, rows, name)
            assert all(rows.get(key) == value for key, value in old_rows.items()), name
            matching = [key for key, value in rows.items() if value[-2] == marker]
            assert len(matching) == 1 and matching[0] not in old_rows and rows[matching[0]][-1] == fixture.REPLY
            current_turns = {matching[0]}
            if identity is not None:
                assert generation == identity, name
            if attached:
                assert generation is not None and turn_processed(workspace, marker), name
            identity = generation
            # Compare before the test itself opens any derived stores;
            # read-only SQLite inspection can affect ephemeral WAL/SHM.
            if not attached:
                assert store_bytes(workspace) == before, name
            marker_path = workspace / "R2" / ".r2-cognitive-set-v1"
            if marker_path.exists():
                marker_bytes = marker_path.read_bytes()
                assert len(marker_bytes) == 72 and marker_bytes[:8] == b"R2CISET1", name
                assert all(any(marker_bytes[i:i+16]) for i in range(8,72,16)), name
                if native_witness is not None:
                    assert marker_bytes == native_witness, name
                native_witness = marker_bytes
            else:
                assert native_witness is None, name
            if attached and build_name == "new-on":
                assert native_witness is not None, name
            stores = store_snapshot(workspace)
            if native_witness is not None:
                assert native_witness[8:24] == stores["workspace"][1], name
                assert native_witness[24:40] == stores["queue"][1], name
                assert native_witness[40:56] == stores["index"][1], name
                with closing(ro(workspace / "cognitive-index.db")) as db:
                    journal = db.execute("SELECT token FROM ci_change_meta WHERE id=1").fetchone()
                    assert journal and native_witness[56:72] == journal[0], name
            if attached:
                assert set(stores) == set(OWNERS)
                assert stores["queue"][2] == stores["index"][1], name
            assert all(stores.get(owner) == token for owner, token in old_stores.items()), name
            history = durable_history(workspace)
            preserve_history(old_history, history, name)
            old_history = history
            if owner_case:
                owner_model_trace(owner_case)
                owner_cases.append(owner_case)
                owner_receipts[owner_case] = owner_action_receipt(workspace, owner_case)
                action_event = owner_receipts[owner_case]["native"]["turn"][0]
                assert action_event not in old_rows and action_event not in current_turns
                current_turns.add(action_event)
                current_owners = native_owner_history(workspace)
                preserve_history(owner_history, current_owners, name + "/native-owners")
                for completed in owner_cases:
                    assert owner_write_processed(workspace, completed), name
                    assert owner_diary_processed(workspace, completed), name
                    owner_action_receipt(workspace, completed, owner_receipts[completed])
                owner_history = current_owners
            expected_new = current_turns | (legacy_duplicates if close_migration and name == "legacy-disabled" else set())
            assert set(rows) - set(old_rows) == expected_new, (name, "unexpected native turn allocation")
            migration_history = None
            if close_migration:
                if attached:
                    migration_history = migrated_history_receipt(
                        workspace, pending_disabled, legacy_duplicates, generation, history, current=current_turns)
                    pending_disabled.clear()
                else:
                    pending_disabled.update(set(rows) - set(old_rows))
                    migration_history = {"disabled_history_pending": sorted(pending_disabled),
                                         "legacy_duplicates": sorted(legacy_duplicates)}
            append_receipt(evidence, {"stage": name, "status": "passed", "build": build_name,
                "opted_in": opted_in, "attached": attached, "native_conversation_id": matching[0],
                "native_installation": installation, "native_conversations": conversations,
                **({"owner_actions": list(owner_receipts.values())} if native_owners else {}),
                **({"migration_history": migration_history} if close_migration else {})})
            old_installation = installation
            old_conversations = conversations
            print(f"PASS {name}: native_id={matching[0]} rows={len(rows)} "
                  f"generation={generation.hex() if generation else 'unenrolled'} "
                  f"derived_stores={len(stores)} receipts={len(history.get('turn_receipts', set()))} "
                  f"extended_decisions={len(history.get('extended_decisions', set()))} "
                  f"extended_results={len(history.get('extended_results', set()))}", flush=True)
            old_rows, old_stores = rows, stores
        if close_migration:
            stage = "migration-closure"
            assert len(legacy_duplicates) == 2 and not pending_disabled
            fresh_result = fresh_installation_matrix(base / "fresh-installations", workspace,
                                                    binaries, url, progress_timeout)
            partial_result = partial_initialization_matrix(base / "partial-initializations", workspace,
                                                            binaries, url, progress_timeout, source_root, sanitize)
            for completed, receipt in owner_receipts.items():
                owner_action_receipt(workspace, completed, receipt)
            closure_result = migration_closure(base, workspace, binaries, url, progress_timeout,
                                               source_root=source_root, fresh_installations=fresh_result,
                                               partial_initializations=partial_result,
                                               legacy_duplicates=legacy_duplicates,
                                               action_files=tuple(case[1] for case in owner_cases))
            for completed, receipt in owner_receipts.items():
                owner_action_receipt(workspace, completed, receipt)
            append_receipt(evidence, {"stage": stage, "status": "completed",
                                      "migration_history": {"legacy_duplicates": sorted(legacy_duplicates),
                                                            "disabled_history_pending": []}})
    except Exception as error:
        append_receipt(evidence, {"stage": stage, "status": "failed", "type": type(error).__name__,
                                  "message": str(error)})
        raise
    finally:
        # Infrastructure cleanup must not hide an original transition
        # failure or make completed transitions imply overall acceptance.
        active_error = sys.exc_info()[0] is not None
        cleanup = []
        if server is not None:
            for stage, close in (("model-server-shutdown", server.shutdown),
                                 ("model-server-close", server.server_close)):
                try:
                    close()
                except Exception as error:
                    cleanup.append((stage, error))
        if thread is not None:
            try:
                thread.join(timeout=3)
                if thread.is_alive():
                    raise RuntimeError("compatibility model fixture thread did not terminate")
            except Exception as error:
                cleanup.append(("model-server-join", error))
        if observer is not None:
            with fixture.LocalOllama.lock:
                fixture.LocalOllama.request_observer = None
            stage = "model-transcript"
            try:
                receipt = observer.retain(base / "model-transcript.json")
                records, _ = read_model_transcript(base, receipt, fixture.CONVERSATION_OPENING)
                if not active_error and not any(row["response"] is not None for row in records):
                    raise ValueError("compatibility model transcript has no observed responses")
                append_receipt(evidence, {"stage": stage, "status": "retained", "receipt": receipt})
            except Exception as error:
                cleanup.append((stage, error))
        for stage, error in cleanup:
            append_receipt(evidence, {"stage": stage, "status": "failed", "type": type(error).__name__,
                                      "message": str(error)})
        if cleanup and not active_error:
            raise RuntimeError("compatibility model fixture cleanup failed") from cleanup[0][1]
    return closure_result


def write_compatibility_record(path: Path, record: dict) -> None:
    path.write_text(json.dumps(record, indent=2, sort_keys=True, allow_nan=False) + "\n", encoding="utf-8")


def run_archived_matrix(base: Path, request: dict) -> int:
    old, new = base / "old", base / "new"
    old_sha, new_sha = request["baseline"], request["candidate"]
    sanitize = request["sanitize"]
    print(f"V38/V39 baseline={old_sha} candidate={new_sha}", flush=True)
    print(f"LOOPBACK fixture={hashlib.sha256(Path(fixture.__file__).read_bytes()).hexdigest()}",
          flush=True)
    binaries = {}
    build_evidence = {
        "baseline": old_sha, "candidate": new_sha, "sanitize": sanitize,
        "fixture_sha256": hashlib.sha256(Path(fixture.__file__).read_bytes()).hexdigest(),
        "harness_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        "binaries": {}, "status": "building",
    }
    def retain_builds():
        write_compatibility_record(base / "build-evidence.json", build_evidence)
    retain_builds()
    for label, source in (("old", old), ("new", new)):
        for mode, enabled in (("off", False), ("on", True)):
            name = label + "-" + mode
            build_evidence["stage"] = name
            retain_builds()
            try:
                binaries[name] = build(source, base, name, enabled, sanitize)
                build_evidence["binaries"][name] = hashlib.sha256(binaries[name].read_bytes()).hexdigest()
            except BaseException as error:
                build_evidence.update(status="failed", failure={
                    "type": type(error).__name__, "message": str(error),
                    "log": name + ".build.log",
                })
                retain_builds()
                raise
            retain_builds()
    build_evidence.update(status="built", stage="complete")
    retain_builds()
    # Match the existing sanitized restoration runners; do not inherit
    # settings that suppress leak checks or allow sanitizer recovery.
    settings = ({"ASAN_OPTIONS": "detect_leaks=1:halt_on_error=1",
                 "UBSAN_OPTIONS": "halt_on_error=1"} if sanitize else {})
    previous = {key: os.environ.get(key) for key in settings}
    try:
        os.environ.update(settings)
        closure_result = matrix(base, binaries, request["progress_timeout"], request["native_owners"],
                                close_migration=request["migration_closure"], source_root=new, sanitize=sanitize)
    finally:
        for key, value in previous.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
    if request["migration_closure"] and closure_result is None:
        raise ValueError("requested migration closure produced no verdict")
    print("PASS: eight executable/runtime transitions preserved exact native conversation rows and store identities; "
          "every enabled transition consolidated its new turn.")
    if request["native_owners"]:
        print("PASS: original legacy diary plus eight explicit linked diaries and exact native writes survived all transitions.")
    if closure_result is not None:
        print(json.dumps(closure_result, sort_keys=True, allow_nan=False), flush=True)
        return 0 if (closure_result["catalog_status"] == "matched" and
                     closure_result["native_catalog_status"] == "complete") else 2
    return 0


def execute_archived(base: Path, request: dict) -> int:
    """Only the selected candidate's compiler, model and matrix may issue a verdict."""
    if not __debug__:
        raise RuntimeError("compatibility matrix requires Python assertions")
    old, new = base / "old", base / "new"
    verdict = base / "compatibility-verdict.json"
    try:
        if (not base.is_absolute() or Path(__file__).resolve() != new / "tests/r2_cognitive_compatibility.py" or
                Path(fixture.__file__).resolve() != new / "tests/r2_offline_conversation_integration.py" or
                any(p.is_symlink() for p in (base, *base.parents, old, new, new / "tests")) or
                not old.is_dir() or not new.is_dir() or
                set(request) != {"baseline", "candidate", "sanitize", "native_owners", "migration_closure", "progress_timeout"} or
                any(not isinstance(sha, str) or len(sha) != 40 or any(c not in "0123456789abcdef" for c in sha)
                    for sha in (request["baseline"], request["candidate"])) or
                request["baseline"] == request["candidate"] or
                any(type(request[key]) is not bool for key in ("sanitize", "native_owners", "migration_closure")) or
                type(request["progress_timeout"]) is not int or request["progress_timeout"] <= 0 or
                (request["migration_closure"] and not request["native_owners"]) or
                json.loads((base / "archive-evidence.json").read_text(encoding="utf-8")) !=
                {"status": "archived", "request": request}):
            raise ValueError("compatibility requires the retained exact candidate archive and request")
        result = run_archived_matrix(base, request)
        if result not in (0, 2):
            raise ValueError("invalid original compatibility verdict")
        write_compatibility_record(verdict, {"request": request,
            "status": "passed" if result == 0 else "partial", "returncode": result})
        return result
    except BaseException as error:
        write_compatibility_record(verdict, {"request": request, "status": "failed",
            "type": type(error).__name__, "message": str(error)})
        raise


def launch_archived(base: Path, request: dict) -> int:
    scripts = base / "new" / "tests"
    launch = base / "compatibility-launch.json"
    bootstrap = (
        "import json, subprocess, sys; from pathlib import Path; "
        "sys.path.insert(0, sys.argv[1]); import r2_cognitive_compatibility as driver\n"
        "try:\n"
        "    result = driver.execute_archived(Path(sys.argv[2]), json.loads(sys.argv[3]))\n"
        "except subprocess.CalledProcessError as error:\n"
        "    raise SystemExit(error.returncode if error.returncode > 0 else 128 - error.returncode)\n"
        "raise SystemExit(result)\n"
    )
    try:
        child = subprocess.run([sys.executable, "-I", "-B", "-c", bootstrap, str(scripts), str(base),
                                json.dumps(request, sort_keys=True)], cwd=scripts)
        if child.returncode not in (0, 2):
            child.check_returncode()
        expected = {"request": request, "status": "passed" if child.returncode == 0 else "partial",
                    "returncode": child.returncode}
        if (not (base / "compatibility-verdict.json").is_file() or
                json.loads((base / "compatibility-verdict.json").read_text(encoding="utf-8")) != expected):
            raise ValueError("archived original compatibility verdict missing or incomplete")
        write_compatibility_record(launch, {"request": request, "status": "complete", "returncode": child.returncode})
        return child.returncode
    except BaseException as error:
        write_compatibility_record(launch, {"request": request, "status": "failed",
            "type": type(error).__name__, "message": str(error)})
        raise


def main() -> int:
    if not __debug__:
        raise RuntimeError("compatibility matrix requires Python assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", default=BASELINE)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--output-dir", type=Path,
                        help="Retain isolated builds, logs, databases and stage evidence in an existing empty directory")
    parser.add_argument("--native-owners", action="store_true",
                        help="Also seed a legacy diary and exercise one exact write and explicit diary per transition")
    parser.add_argument("--migration-closure", action="store_true",
                        help="Require legacy duplicate and disabled-history recovery; retain the actual catalog and exercise detached native/derived refusal and recovery")
    # The pinned baseline scans one native event per source-lane visit.
    # With the full legacy action and duplicate seed, 600 seconds ended
    # on event 68 of 69 before the action and Diary checks could start.
    parser.add_argument("--progress-timeout", type=int, default=900,
                        help="Seconds allowed for each newly persisted turn to be consolidated "
                             "by the legacy one-unit scheduler")
    args = parser.parse_args()
    if args.progress_timeout <= 0:
        parser.error("progress timeout must be positive")
    output = args.output_dir
    if args.migration_closure and (not args.native_owners or output is None):
        parser.error("--migration-closure requires --native-owners and a retained --output-dir")
    if output is not None:
        output = output.absolute()
        if (not output.is_dir() or any(path.is_symlink() for path in (output, *output.parents)) or
                any(output.iterdir())):
            parser.error("output directory must be an existing empty non-symlink directory")
        print(f"Retaining isolated compatibility artifacts in {output}", flush=True)
    with (tempfile.TemporaryDirectory(prefix="r2-cognitive-compatibility-") if output is None
          else nullcontext(str(output))) as tmp:
        base = Path(tmp)
        old, new = base / "old", base / "new"
        archive_evidence = base / "archive-evidence.json"
        stage = "archive-baseline"
        try:
            old_sha = archive(args.baseline, old)
            stage = "archive-candidate"
            new_sha = archive(args.candidate, new)
            if old_sha == new_sha:
                parser.error("baseline and candidate must differ")
        except BaseException as error:
            write_compatibility_record(archive_evidence, {"status": "failed", "stage": stage,
                "baseline_ref": args.baseline, "candidate_ref": args.candidate,
                "type": type(error).__name__, "message": str(error)})
            raise
        request = {"baseline": old_sha, "candidate": new_sha, "sanitize": args.sanitize,
                   "native_owners": args.native_owners, "migration_closure": args.migration_closure,
                   "progress_timeout": args.progress_timeout}
        write_compatibility_record(archive_evidence, {"status": "archived", "request": request})
        return launch_archived(base, request)


if __name__ == "__main__":
    raise SystemExit(main())
