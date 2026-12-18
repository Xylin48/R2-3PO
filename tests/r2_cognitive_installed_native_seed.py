"""Preserve original initialized native fixture evidence around an installed seed."""
from collections import Counter
from contextlib import closing
import sqlite3
import hashlib

import r2_cognitive_prepared_set_checkpoint as prepared
from r2_cognitive_native_installation_receipt import OWNERS as NATIVE_OWNERS, regular_identity
from r2_cognitive_single_file import objects, sequence_rows, table_columns
from r2_cognitive_topology_inventory import identifier

INSTALLED_NATIVE = tuple(sorted(NATIVE_OWNERS))
MEMORY = "r2_memory.db"


def ro(path):
    return sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)


def template_receipt(template):
    """Require an independently sealed, initialized native-only fixture."""
    receipt = prepared.audit.verify_snapshot_manifest(template)
    if (receipt["status"] != "verified" or receipt["cognitive_configured"] is not False or
            set((*INSTALLED_NATIVE, prepared.INITIALIZED)) != set(receipt["present"])):
        raise ValueError("complete sealed native-only installation template required")
    if (template / prepared.WITNESS).exists() or (template / prepared.WITNESS).is_symlink():
        raise ValueError("native template already belongs to a derived installation")
    for name, table in NATIVE_OWNERS.items():
        with closing(ro(template / name)) as db:
            if db.execute("SELECT name FROM main.sqlite_schema WHERE type='table' AND name=?",
                          (table,)).fetchall() != [(table,)]:
                raise ValueError(f"native template owner table missing: {name}/{table}")
    if prepared.audit.verify_snapshot_manifest(template) != receipt:
        raise ValueError("native template changed during readback")
    return receipt


def table_state(db, table):
    # Preserve storage classes and hidden row identities, including the
    # multiplicity of rows in a table without a primary key.
    _, columns, _ = table_columns(db, table)
    projection = ",".join(f"typeof({identifier(col)}),{identifier(col)}" for col in columns)
    return Counter(db.execute(f"SELECT {projection} FROM main.{identifier(table)}"))


def verify_installed_seed(template_memory, seeded_memory):
    """The original C owner appends evidence, never replaces prior rows."""
    if not __debug__:
        raise RuntimeError("installed seed verification requires Python assertions")
    additions = {"r2_log_events": 53, "r2_log_conversations": 53, "r2_sensory_journal": 1}
    with closing(ro(template_memory)) as old, closing(ro(seeded_memory)) as new:
        old.execute("BEGIN")
        new.execute("BEGIN")
        original, current = objects(old), objects(new)
        existing_identity = any(name == "r2_ci_store_identity" for _, name, _, _ in original)
        assert original == [row for row in current if existing_identity or row[1] != "r2_ci_store_identity"]
        for kind, name, _, _ in original:
            if kind != "table":
                continue
            before, after = table_state(old, name), table_state(new, name)
            assert not (before - after), name
            assert sum((after - before).values()) == additions.get(name, 0), name
        base, = old.execute(
            "SELECT max(n) FROM (SELECT COALESCE(max(id),0) AS n FROM r2_log_events "
            "UNION ALL SELECT COALESCE(max(id),0) FROM r2_log_conversations "
            "UNION ALL SELECT COALESCE(max(seq),0) FROM sqlite_sequence "
            "WHERE name IN ('r2_log_events','r2_log_conversations'))").fetchone()
        assert new.execute("SELECT id,utc_time,local_time,monotonic_ms,category,event_type,summary,source "
                           "FROM r2_log_events WHERE id>? ORDER BY id", (base,)).fetchall() == [
            (base+i, "2026-12-12 00:00:00", "2026-12-12 00:00:00", i,
             "conversation", "conversation_turn", "test turn", "r2_talk") for i in range(1, 54)]
        assert new.execute("SELECT id,event_id,user_text,assistant_text FROM r2_log_conversations "
            "WHERE event_id>? ORDER BY event_id", (base,)).fetchall() == [
                (base+i, base+i, f"reported preference {i}", "assistant interpretation") for i in range(1, 54)]
        assert new.execute("SELECT event_id,journal_kind FROM r2_sensory_journal "
            "WHERE event_id>?", (base,)).fetchall() == [(base+3, "conversation")]
        sequences = dict(sequence_rows(old))
        sequences.update(r2_log_events=base+53, r2_log_conversations=base+53)
        assert dict(sequence_rows(new)) == sequences
        identity = new.execute("SELECT id,generation FROM main.r2_ci_store_identity").fetchall()
        assert (len(identity) == 1 and identity[0][0] == 1 and type(identity[0][1]) is bytes and
                len(identity[0][1]) == 16 and any(identity[0][1]))
        assert not new.execute("PRAGMA foreign_key_check").fetchall()
        return base

def qualifying_native_receipt(memory, action, *, request, response, content, entry, original_path):
    """Bind the original accepted turn, action, and exact linked Diary to a stopped copy.

    The action event names the originating workspace, not the relocated copy.
    Compare that historical path without rewriting native evidence.
    """
    identity = regular_identity(action, nonempty=True)
    payload = action.read_bytes()
    if payload != content.encode("utf-8"):
        raise ValueError("qualifying original action bytes differ")
    with closing(ro(memory)) as db:
        db.execute("BEGIN")
        turns = db.execute(
            "SELECT e.id,c.id,e.category,e.event_type,e.source,c.user_text,c.assistant_text "
            "FROM r2_log_events e JOIN r2_log_conversations c ON c.event_id=e.id "
            "WHERE c.user_text=?", (request,)).fetchall()
        writes = db.execute(
            "SELECT id,category,event_type,source,summary,details FROM r2_log_events "
            "WHERE event_type='write_succeeded' AND summary=?",
            (f"write_succeeded: {original_path} (success)",)).fetchall()
        diaries = db.execute(
            "SELECT id,entry,created_at FROM diary_entries WHERE entry=?", (entry,)).fetchall()
        reflections = db.execute(
            "SELECT d.id,e.id,e.category,e.event_type,e.source,e.details "
            "FROM diary_entries d JOIN r2_sensory_journal_reflection_links l ON l.diary_entry_id=d.id "
            "JOIN r2_log_events e ON e.id=l.event_id WHERE d.entry=? AND e.event_type='reflection_completed'",
            (entry,)).fetchall()
    if (len(turns) != 1 or turns[0][2:] != ("conversation", "conversation_turn", "r2_talk", request, response)
            or len(writes) != 1 or writes[0][1:] != ("filesystem", "write_succeeded", "filesystem",
                f"write_succeeded: {original_path} (success)", "Workspace write completed.")
            or len(diaries) != 1 or len(reflections) != 1
            or reflections[0][0] != diaries[0][0]
            or reflections[0][2:] != ("thinking", "reflection_completed", "internal_thinking", entry)):
        raise ValueError("qualifying native turn/action/Diary identity differs")
    if regular_identity(action, nonempty=True) != identity or action.read_bytes() != payload:
        raise ValueError("qualifying action changed during readback")
    return {"turn": list(turns[0]), "write": list(writes[0]), "diary": list(diaries[0]),
            "reflection": list(reflections[0]), "action_sha256": hashlib.sha256(payload).hexdigest()}
