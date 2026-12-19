"""G01/G02 focused receipt and ownership regressions, not core acceptance."""
import ast
from collections import Counter, defaultdict
import hashlib
from pathlib import Path
import sqlite3
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from r2_cognitive_native_conversation_receipt import (
    ARCHIVES, EVENTS, preserve_conversation_receipt, require_complete_archive,
)
from r2_cognitive_runtime_objects import declared_objects, declared_foreign_keys, source_receipt
from r2_cognitive_runtime_schema import declared_tables
from r2_cognitive_topology_inventory import schema_catalog

ROOT = Path(__file__).resolve().parents[1]


def migration_helpers():
    # Execute the actual acceptance functions without starting a core.
    path = ROOT / "tests/r2_cognitive_compatibility.py"
    tree = ast.parse(path.read_text(encoding="utf-8"))
    names = {"legacy_duplicate_history", "migrated_history_receipt"}
    ns = {}
    exec(compile(ast.Module(body=[n for n in tree.body if isinstance(n, ast.FunctionDef)
                                 and n.name in names], type_ignores=[]), str(path), "exec"), ns)
    assert names <= ns.keys()
    return ns


class MigrationInventoryTests(unittest.TestCase):
    def test_reviewed_declarations(self):
        tables = declared_tables()
        objects = declared_objects(tables)
        fks = declared_foreign_keys(tables)
        self.assertEqual(source_receipt(ROOT)["status"], "matched")
        self.assertEqual({role: len(t) for role, t in tables.items()},
                         {"workspace": 45, "queue": 4, "index": 55})
        self.assertEqual({role: len(f) for role, f in fks.items()},
                         {"workspace": 54, "queue": 1, "index": 51})
        for role, count in (("workspace", (16, 101)), ("queue", (2, 0)), ("index", (20, 73))):
            kinds = Counter(kind for kind, _ in objects[role])
            self.assertEqual((kinds["index"], kinds["trigger"]), count)

    def test_schema_object_and_composite_fk_comparison(self):
        import r2_cognitive_runtime_objects as owner
        from tempfile import TemporaryDirectory
        tables = {"workspace": {n: {"source": "fixture.h"} for n in ("parent", "child")}}
        decl = {("table", n): {"owner": n, "source": "fixture.h"} for n in tables["workspace"]}
        decl[("index", "child_lookup")] = {"owner": "child", "source": "fixture.h"}
        decl[("trigger", "child_guard")] = {"owner": "child", "source": "fixture.h"}
        expected = {"workspace": [("child", ("a", "b"), "parent", ("x", "y"), "NO ACTION", "CASCADE")]}
        sql = ("CREATE TABLE parent(x,y,PRIMARY KEY(x,y));"
               "CREATE TABLE child(a,b,FOREIGN KEY(a,b) REFERENCES parent(x,y) ON DELETE CASCADE);"
               "CREATE INDEX child_lookup ON child(a,b);"
               "CREATE TRIGGER child_guard AFTER INSERT ON child BEGIN SELECT 1; END;")
        def compare(statement):
            with TemporaryDirectory() as td:
                path = Path(td) / "fixture.db"
                db = sqlite3.connect(path)
                try:
                    db.executescript(statement)
                finally:
                    db.close()
                actual = schema_catalog(path)
                return owner.compare_schema_ownership(
                    {"roles": {"workspace": actual}, "schema_object_name_collisions": {}}, tables)["status"]
        with patch.object(owner, "declared_objects", return_value={"workspace": decl}), \
             patch.object(owner, "declared_foreign_keys", return_value=expected):
            self.assertEqual(compare(sql), "matched")
            for bad in (sql.replace("ON DELETE CASCADE", "ON DELETE RESTRICT"),
                        sql.replace("REFERENCES parent(x,y)", "REFERENCES parent(y,x)"),
                        sql + "DROP INDEX child_lookup;",
                        sql + "DROP TRIGGER child_guard; CREATE TRIGGER child_guard AFTER INSERT ON parent BEGIN SELECT 1; END;"):
                self.assertEqual(compare(bad), "different")

    def test_legacy_duplicate_and_current_receipt(self):
        ns = migration_helpers()
        data = {1: ("old", "reply")}
        def launch(binary, workspace, url, marker, opted, attached, log, timeout):
            self.assertFalse(attached)
            data[max(data) + 1] = ("conversation", "dialogue", "user", marker, "reply")
        def archived_conversations(_):
            return {
                "records": [{"event_id": event, "archive_id": event, "pending": False, "memory_saved": 0,
                             "immutable_sha256": hashlib.sha256(repr(row).encode("utf-8")).hexdigest()}
                            for event, row in data.items()],
                "sequences": {EVENTS: max(data), ARCHIVES: max(data)},
            }
        ns.update(fixture=SimpleNamespace(REPLY="reply"), native_snapshot=lambda _: (dict(data), None),
                  native_conversation_receipt=archived_conversations,
                  require_complete_archive=require_complete_archive,
                  preserve_conversation_receipt=preserve_conversation_receipt,
                  store_bytes=lambda _: {}, run_case=launch)
        self.assertEqual(ns["legacy_duplicate_history"](None, None, None, Path("."), 5), {2, 3})
        ns["run_case"] = lambda *args: None
        with self.assertRaises(AssertionError):
            ns["legacy_duplicate_history"](None, None, None, Path("."), 5)
        stage = dict(admitted=True, published=True, acknowledged=True, revision=2, digest="ab"*32)
        stages = {2: dict(stage), 3: dict(stage)}
        obs = dict(cohorts={k: dict(remaining=0) for k in ("disabled_history", "legacy_duplicates")},
                   event_stages=stages)
        g, d = b"g"*16, bytes.fromhex(stage["digest"])
        rows = {(g, 2, 2, 2, d, 1, 11), (g, 2, 3, 2, d, 1, 12)}
        with patch.dict(sys.modules, {"r2_cognitive_workload_progress":
                                     SimpleNamespace(progress=lambda *a, **kw: obs)}):
            receipt = ns["migrated_history_receipt"]
            self.assertEqual(receipt(None, {2, 3}, {2, 3}, g, {"turn_receipts": rows})["current_episodes"],
                             {2: 11, 3: 12})
            for bad in ({(g, 2, 2, 1, d, 1, 11), (g, 2, 3, 2, d, 1, 12)},
                        {(g, 2, 2, 2, d, 1, 11), (g, 2, 3, 2, d, 1, 11)}):
                with self.assertRaises(AssertionError):
                    receipt(None, {2, 3}, {2, 3}, g, {"turn_receipts": bad})
            stages[3]["acknowledged"] = False
            with self.assertRaises(AssertionError):
                receipt(None, {2, 3}, {2, 3}, g, {"turn_receipts": rows})


if __name__ == "__main__":
    unittest.main()
