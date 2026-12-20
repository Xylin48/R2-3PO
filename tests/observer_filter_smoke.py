#!/usr/bin/env python3
"""Smoke-test observer privacy filtering without a desktop."""
import importlib.util
from pathlib import Path
path = Path(__file__).resolve().parents[1] / "Observer.py"
source_text = path.read_text(encoding="utf-8")
poll_start = source_text.index("    def poll():")
poll_end = source_text.index("    def close():", poll_start)
poll = source_text[poll_start:poll_end]
assert "if not tree.exists(item_id):" in poll, "retries must not insert duplicate UI rows"
assert "last_id = 0" in poll and "persist_activity_page(" in poll and "last_id = next_cursor" in poll, (
    "the Activity file replays historical approved rows and only advances after full-page persistence"
)
assert "except OSError as exc:" in poll and "activity_file_error = True" in poll, (
    "a failed Activity.txt append leaves its page eligible for retry"
)
assert "/home/x/R2_Home/R2_Log/Activity.txt" in source_text
assert "/home/x/R2_Home/R2_Diary/Activity.txt" not in source_text
spec = importlib.util.spec_from_file_location("r2_observer", path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
assert module.is_observer_event("world", "object_moved")
assert module.is_observer_event("world", "creator_gift")
assert module.is_observer_event("world", "enjoyment_changed")
assert module.is_observer_event("world", "addiction_status_changed")
assert module.is_observer_event("media", "activity_ended")
assert module.is_observer_event("world", "location_changed")
assert module.is_observer_event("world", "gameboy_device_action")
assert module.is_observer_event("world", "gameboy_game_started")
assert module.is_observer_event("world", "gameboy_game_event")
assert module.is_observer_event("world", "tv_display_opened")
assert module.is_observer_event("world", "tv_display_closed")
assert module.is_observer_event("world", "tv_power")
assert module.is_observer_event("world", "vcr_tape_inserted")
assert module.is_observer_event("world", "vcr_transport_changed")
assert module.is_observer_event("world", "vcr_tape_ejected")
assert not module.is_observer_event("world", "controller_input")
assert not module.is_observer_event("conversation", "conversation_turn")
assert not module.is_observer_event("thinking", "thought")
assert not module.is_observer_event("thinking", "diary_entry_linked")
assert not module.is_observer_event("world", "internal_notification")
assert not module.is_observer_event("world", "unknown_new_event")
print("Observer allowlist smoke test passed.")

from pathlib import Path
import tempfile

with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "R2_Diary" / "Activity.txt"
    module.append_activity_line(output, "2026-10-09 09:15:00", "R2 moved to kitchen.", 17)
    module.append_activity_line(output, "2026-10-09 09:16:00", "R2 picked up a book.", 18)
    # Retrying the same event after a reported write error must not duplicate it.
    module.append_activity_line(output, "2026-10-09 09:16:00", "R2 picked up a book.", 18)
    contents = output.read_text(encoding="utf-8")
    assert contents.count("R2-3PO Activity Log") == 1
    assert contents.count("(event #18)") == 1
    assert "[2026-10-09 09:15:00] R2 moved to kitchen. (event #17)" in contents
    assert "[2026-10-09 09:16:00] R2 picked up a book. (event #18)" in contents
    assert contents.index("R2 moved to kitchen") < contents.index("R2 picked up a book")
print("Activity.txt append smoke test passed.")

import sqlite3

# A closed Observer does not imply its existing Life Log events vanish. Replay
# every permitted event without exposing private entries or rewriting lines.
with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "R2_Log" / "Activity.txt"
    db = sqlite3.connect(":memory:")
    db.row_factory = sqlite3.Row
    db.execute("CREATE TABLE r2_log_events "
               "(id INTEGER PRIMARY KEY,local_time TEXT,category TEXT,event_type TEXT,summary TEXT)")
    db.executemany("INSERT INTO r2_log_events VALUES(?,?,?,?,?)", [
        (1, "2026-11-14", "world", "object_added", "First public event"),
        (2, "2026-11-14", "thinking", "thought", "PRIVATE THOUGHT"),
        (3, "2026-11-14", "world", "object_moved", "Second public event"),
        (4, "2026-11-14", "world", "object_added", "Summary quotes (event #99) but is event four"),
        (5, "2026-11-14", "world", "internal_notification", "PRIVATE NOTIFICATION"),
        (99, "2026-11-14", "media", "activity_ended", "Independent event ninety-nine"),
    ])
    writer = module.ActivityWriter(output)
    cursor = 0
    while cursor < 99:
        cursor, _ = module.reconcile_activity_page(db, writer, cursor, 99, batch_size=2)
    contents = output.read_text(encoding="utf-8")
    for event_id in (1, 3, 4, 99):
        assert contents.count(f"(event #{event_id})\n") == 1
    assert "PRIVATE" not in contents
    assert contents.index("(event #1)\n") < contents.index("(event #3)\n")
    assert contents.index("(event #4)\n") < contents.index("(event #99)\n")

    # Simulate closing the popup with two more events written to the Life Log.
    db.execute("INSERT INTO r2_log_events VALUES(100,'2026-11-14','world','object_added','While popup closed')")
    db.execute("INSERT INTO r2_log_events VALUES(101,'2026-11-14','conversation','conversation_turn','PRIVATE DIALOGUE')")
    writer = module.ActivityWriter(output)
    cursor = 0
    while cursor < 101:
        cursor, _ = module.reconcile_activity_page(db, writer, cursor, 101, batch_size=2)
    contents = output.read_text(encoding="utf-8")
    for event_id in (1, 3, 4, 99, 100):
        assert contents.count(f"(event #{event_id})\n") == 1
    assert "While popup closed" in contents and "PRIVATE DIALOGUE" not in contents

    # A crash after a partial line cannot cause the next record to overwrite
    # the torn bytes, misidentify its event ID, or invent a repaired record.
    with output.open("ab") as stream:
        stream.write(b"[partial unsynced event ")
    before = output.read_bytes()
    try:
        writer.append("2026-11-14", "must not publish over incomplete history", 102)
    except OSError:
        pass
    else:
        raise AssertionError("a partial final Activity line was accepted")
    assert output.read_bytes() == before
    db.close()
print("Observer restart backfill, full-file dedupe, and torn-log refusal passed.")

with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "Activity.txt"
    writer = module.ActivityWriter(output)
    output.write_bytes(module.ACTIVITY_HEADER[:21])
    writer.append("2026-11-14", "First archived event", 1)
    complete = output.read_bytes()
    assert complete.startswith(module.ACTIVITY_HEADER)
    assert complete.count(b"(event #1)\n") == 1

    exact = "[2026-11-14] A camera event 🐈 was observed. (event #2)\n".encode("utf-8")
    cutoff = exact.index("🐈".encode("utf-8")) + 2
    with output.open("ab") as stream:
        stream.write(exact[:cutoff])
    torn = output.read_bytes()
    writer = module.ActivityWriter(output)
    writer.append("2026-11-14", "First archived event", 1)
    assert output.read_bytes() == torn
    writer.append("2026-11-14", "A camera event 🐈 was observed.", 2)
    assert output.read_bytes() == complete + exact
    writer.append("2026-11-14", "A camera event 🐈 was observed.", 2)
    writer.append("2026-11-14", "Another event", 3)
    assert output.read_bytes() == complete + exact + b"[2026-11-14] Another event (event #3)\n"
print("Observer repaired known interrupted header and UTF-8 event bytes without rewriting history.")


# Rotation/truncation while the Observer stays open must replay the original
# public history, even when no new event has appeared in the Life Log.
with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "Activity.txt"
    rotated = Path(directory) / "Activity.old"
    db = sqlite3.connect(":memory:")
    db.row_factory = sqlite3.Row
    db.execute("CREATE TABLE r2_log_events "
               "(id INTEGER PRIMARY KEY,local_time TEXT,category TEXT,event_type TEXT,summary TEXT)")
    db.executemany("INSERT INTO r2_log_events VALUES(?,?,?,?,?)", [
        (1, "2026-11-26", "world", "object_added", "First"),
        (2, "2026-11-26", "thinking", "thought", "PRIVATE"),
        (3, "2026-11-26", "media", "activity_ended", "Third"),
    ])
    writer = module.ActivityWriter(output)
    cursor, _ = module.reconcile_activity_page(db, writer, 0, 3)
    original = output.read_bytes()
    assert cursor == 3 and b"PRIVATE" not in original
    output.rename(rotated)
    cursor, _ = module.reconcile_activity_page(db, writer, cursor, 3, batch_size=1)
    assert cursor == 1
    while cursor < 3:
        cursor, _ = module.reconcile_activity_page(db, writer, cursor, 3, batch_size=1)
    assert output.read_bytes() == original == rotated.read_bytes()
    output.write_bytes(b"")
    cursor, _ = module.reconcile_activity_page(db, writer, cursor, 3)
    assert cursor == 3 and output.read_bytes() == original

    # The caller retains the old cursor on a failed replacement page. The
    # restart must survive both an initial failure and a partially written page.
    for fail_id in (1, 3):
        output.write_bytes(b"")
        saved_append = writer.append
        def fail_once(*args, **kwargs):
            if args[2] == fail_id:
                writer.append = saved_append
                raise OSError(module.errno.EIO, "injected replacement page failure")
            return saved_append(*args, **kwargs)
        writer.append = fail_once
        try:
            module.reconcile_activity_page(db, writer, cursor, 3)
        except OSError as exc:
            assert exc.errno == module.errno.EIO
        else:
            raise AssertionError("replacement page unexpectedly succeeded")
        cursor, _ = module.reconcile_activity_page(db, writer, cursor, 3)
        assert cursor == 3 and output.read_bytes() == original

    # A replacement between the page's cursor check and its first append
    # must fail that page rather than publish event four ahead of the past.
    db.execute("INSERT INTO r2_log_events VALUES(4,'2026-11-26','world','object_added','Fourth')")
    saved_append = writer.append
    def rotate_before_append(*args, **kwargs):
        output.rename(rotated)
        writer.append = saved_append
        return saved_append(*args, **kwargs)
    writer.append = rotate_before_append
    try:
        module.reconcile_activity_page(db, writer, cursor, 4)
    except OSError as exc:
        assert exc.errno == module.errno.ESTALE
    else:
        raise AssertionError("replay accepted a changed Activity file mid-page")
    assert output.read_bytes() == b""
    cursor, _ = module.reconcile_activity_page(db, writer, cursor, 4)
    assert cursor == 4
    assert output.read_bytes() == original + b"[2026-11-26] Fourth (event #4)\n"
    db.close()
assert poll.index("= observer_snapshot(") < poll.index("display_cutoff = next_display") < poll.index("persist_activity_page(")
assert poll.index("except OSError as exc:") < poll.index("last_id = next_cursor")

# A blocked historical file cannot hold back the live public-event cursor.
with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "Activity.txt"
    db = sqlite3.connect(":memory:")
    db.row_factory = sqlite3.Row
    db.execute("CREATE TABLE r2_log_events "
               "(id INTEGER PRIMARY KEY,local_time TEXT,category TEXT,event_type TEXT,summary TEXT)")
    db.executemany("INSERT INTO r2_log_events VALUES(?,?,?,?,?)", [
        (i, "2026-11-26", "world", "object_added", str(i))
        for i in range(1, 11)
    ])
    writer = module.ActivityWriter(output)
    archive_cursor = 0
    display_cursor = 10
    db.executemany("INSERT INTO r2_log_events VALUES(?,?,?,?,?)", [
        (11, "2026-11-26", "thinking", "thought", "PRIVATE"),
        (12, "2026-11-26", "world", "object_moved", "New public event"),
    ])
    output.write_bytes(b"unrecoverable partial line")
    display_cursor, rows = module.public_event_page(db, display_cursor, 12, batch_size=2)
    assert display_cursor == 12 and [row["id"] for row in rows] == [12]
    try:
        archive_cursor, _ = module.reconcile_activity_page(db, writer, archive_cursor, 12, batch_size=2)
    except OSError:
        pass
    else:
        raise AssertionError("historical file failure was not reported")
    assert archive_cursor == 0
    db.execute("INSERT INTO r2_log_events VALUES(13,'2026-11-26','media','activity_ended','Newer public event')")
    display_cursor, rows = module.public_event_page(db, display_cursor, 13, batch_size=2)
    assert display_cursor == 13 and [row["id"] for row in rows] == [13]
    output.unlink()
    archive_cursor, rows = module.reconcile_activity_page(db, writer, archive_cursor, 13, batch_size=2)
    assert archive_cursor == 2 and [row["id"] for row in rows] == [1, 2]
    while archive_cursor < 13:
        archive_cursor, _ = module.reconcile_activity_page(db, writer, archive_cursor, 13, batch_size=2)
    assert "PRIVATE" not in output.read_text(encoding="utf-8")
    assert module.public_event_page(db, display_cursor, 13, batch_size=2) == (13, [])
    db.close()
print("Observer live rotation, truncation, mid-page replacement and popup high-water regression passed.")


# Enrolled native identity and public row content belong to one snapshot.
# A different generation can reuse numeric IDs even if summaries happen
# to be identical; the original file remains append-only.
with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "Activity.txt"
    db = sqlite3.connect(":memory:")
    db.row_factory = sqlite3.Row
    db.execute("CREATE TABLE r2_log_events "
               "(id INTEGER PRIMARY KEY,local_time TEXT,category TEXT,event_type TEXT,summary TEXT)")
    db.executemany("INSERT INTO r2_log_events VALUES(?,?,?,?,?)", [
        (1, "2026-12-20", "world", "object_added", "Same public bytes"),
        (2, "2026-12-20", "thinking", "thought", "PRIVATE"),
    ])
    db.commit()
    writer = module.ActivityWriter(output)
    def read_and_save(previous_generation=None, previous_latest=None, display=None, archive=0):
        generation, latest, reset, cutoff, live, cursor, rows = module.observer_snapshot(
            db, previous_generation, previous_latest, display, archive, batch_size=2
        )
        assert not db.in_transaction
        module.persist_activity_page(writer, cursor, rows, generation)
        return generation, latest, reset, cutoff, cursor, [row["id"] for row in live]

    assert read_and_save() == (None, 2, True, 2, 2, [1])
    legacy = output.read_bytes()
    a, b = b"a"*16, b"b"*16
    db.execute("CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB)")
    db.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (a,))
    db.execute("INSERT INTO r2_log_events VALUES(3,'2026-12-20','media','activity_ended','A only')")
    db.commit()
    assert read_and_save(None, 2, 2, 2) == (a, 3, True, 3, 3, [1,3])
    enrolled = output.read_bytes()
    baseline = module.ACTIVITY_BASELINE_PREFIX + a.hex().encode() + b"\n"
    assert enrolled.startswith(legacy + baseline)
    assert enrolled.count(b"(event #1)\n") == 1
    assert enrolled.count(b"(event #3)\n") == 1
    assert b"PRIVATE" not in enrolled
    # Restart must not lose the first replay baseline or duplicate rows.
    writer = module.ActivityWriter(output)
    assert read_and_save() == (a, 3, True, 3, 3, [1,3])
    assert output.read_bytes() == enrolled

    db.execute("UPDATE r2_ci_store_identity SET generation=?", (b,))
    db.execute("UPDATE r2_log_events SET summary='B only' WHERE id=3")
    db.commit()
    assert read_and_save(a, 3, 3, 3) == (b, 3, True, 3, 3, [1,3])
    both = output.read_bytes()
    assert both.startswith(enrolled)
    assert both.count(b"(event #1)\n") == 2  # identical public bytes, distinct lineage
    assert both.count(b"(event #3)\n") == 2
    assert b"PRIVATE" not in both
    writer = module.ActivityWriter(output)
    assert read_and_save() == (b, 3, True, 3, 3, [1,3])
    assert output.read_bytes() == both

    # Same-generation divergent restore is not automatically reconciled.
    # Exact known scoped IDs with changed public content refuse archival
    # publication; the independent live snapshot still exposes the row.
    db.execute("UPDATE r2_log_events SET summary='Conflicting B' WHERE id=1")
    db.execute("DELETE FROM r2_log_events WHERE id=3")
    db.commit()
    generation, latest, reset, cutoff, live, cursor, rows = module.observer_snapshot(
        db, b, 3, 3, 3
    )
    assert (generation, latest, reset, cutoff, cursor) == (b, 2, True, 2, 2)
    assert [row["summary"] for row in live] == ["Conflicting B"]
    try:
        module.persist_activity_page(writer, cursor, rows, generation)
    except OSError as exc:
        assert exc.errno == module.errno.ESTALE
    else:
        raise AssertionError("divergent same-generation event silently deduplicated")
    assert output.read_bytes() == both

    # Missing identity on a previously enrolled archive is not a license
    # to silently classify current numeric IDs as the former lineage.
    db.execute("DROP TABLE r2_ci_store_identity")
    db.commit()
    try:
        read_and_save(b, 2, 2, 2)
    except OSError as exc:
        assert exc.errno == module.errno.ESTALE
    else:
        raise AssertionError("unidentified source entered enrolled archive")
    assert output.read_bytes() == both
    db.execute("CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB)")
    db.execute("INSERT INTO r2_ci_store_identity VALUES(1,zeroblob(16))")
    db.commit()
    try:
        module.observer_snapshot(db, None, None, None, 0)
    except sqlite3.DatabaseError:
        assert not db.in_transaction
    else:
        raise AssertionError("malformed identity treated as legacy")
    db.close()

# The file's scoped event prefix and legacy baseline are durable
# independently of a popup session. Preserve exact torn-record repair
# when the complete generation token is present.
with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "Activity.txt"
    generation = b"z"*16
    module.append_activity_line(output, "2026-12-20", "Legacy", 1)
    baseline = module.ACTIVITY_BASELINE_PREFIX + generation.hex().encode() + b"\n"
    with output.open("ab") as stream:
        stream.write(baseline[:-1])
    writer = module.ActivityWriter(output)
    writer.append("2026-12-20", "Legacy", 1, generation=generation)
    prior = output.read_bytes()
    assert prior.endswith(baseline)
    record = (b"R2 Life Log event " + generation.hex().encode() +
              b" [2026-12-20] Second (event #2)\n")
    with output.open("ab") as stream:
        stream.write(record[:-4])
    writer = module.ActivityWriter(output)
    writer.append("2026-12-20", "Second", 2, generation=generation)
    assert output.read_bytes() == prior + record
    with output.open("ab") as stream:
        stream.write(b"R2 Life Log event ")
    torn = output.read_bytes()
    try:
        writer.append("2026-12-20", "Third", 3, generation=generation)
    except OSError:
        pass
    else:
        raise AssertionError("ambiguous torn store identity was invented")
    assert output.read_bytes() == torn
print("Observer native generation, public-byte conflict, legacy replay and torn identity contracts passed.")


# A read-only SQLite handle is bound to its opened file, not to future
# replacements of the configured path. The popup checks that path identity
# before and after its snapshot, and reopens/resets when it changes.
with tempfile.TemporaryDirectory() as directory:
    previous_path = module.DATABASE
    path = Path(directory) / "life.db"
    replacement = Path(directory) / "replacement.db"
    def seed(path, generation, summary):
        with sqlite3.connect(path) as db:
            db.execute("CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB)")
            db.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (generation,))
            db.execute("CREATE TABLE r2_log_events "
                       "(id INTEGER PRIMARY KEY,local_time TEXT,category TEXT,event_type TEXT,summary TEXT)")
            db.execute("INSERT INTO r2_log_events VALUES(1,'2026-12-20','world','object_added',?)", (summary,))
        db.close()
    seed(path, b"a"*16, "Old path")
    seed(replacement, b"b"*16, "New path")
    module.DATABASE = path
    old_identity = module.database_path_identity()
    old = module.open_database()
    try:
        assert module.observer_snapshot(old, None, None, None, 0)[0] == b"a"*16
        replacement.replace(path)
        assert module.database_path_identity() != old_identity
    finally:
        old.close()
    reopened = module.open_database()
    try:
        snapshot = module.observer_snapshot(reopened, b"a"*16, 1, 1, 1)
        assert snapshot[0] == b"b"*16 and snapshot[2]
        assert [row["summary"] for row in snapshot[4]] == ["New path"]
        assert reopened.execute("PRAGMA query_only").fetchone()[0] == 1
    finally:
        reopened.close()
        module.DATABASE = previous_path
assert poll.count("database_path_identity()") >= 4
print("Observer configured-path replacement is detected without writing the native store.")
