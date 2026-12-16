"""Detached fixture orchestration tests; no R2 core or actual catalog acceptance."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_migration_closure import (FAULTS, MODES, OWNERS, fault_plan, image,
    main_images, materialize, refusal_diagnostic, run_refusals, snapshot_mapping)


class MigrationClosureTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.seal = self.root / "seal"
        self.seal.mkdir()
        for name in snapshot_mapping():
            path = self.seal / name
            path.parent.mkdir(parents=True, exist_ok=True)
            if name.endswith(".db"):
                with closing(sqlite3.connect(path)) as db, db:
                    table = OWNERS.get(name, "derived_fixture")
                    db.execute(f"CREATE TABLE {table}(value TEXT)")
                    db.execute(f"INSERT INTO {table} VALUES (?)", (name,))
            else:
                path.write_bytes(b"witness" if name.endswith("set-v1") else b"")
        self.workspace = self.root / "workspace"
        materialize(self.seal, self.workspace)
        self.original = main_images(self.workspace)
        self.sealed = {name: image(self.seal / name) for name in snapshot_mapping()}
        self.calls = iter(fault_plan())
        self.recovered = []

    def launch(self, mode, workspace):
        expected_mode, owner, fault = next(self.calls)
        self.assertEqual(mode, expected_mode)
        path = workspace / "R2" / owner
        prefix = "could not verify the established database set\n"
        if fault == "missing":
            self.assertFalse(path.exists())
            return 1, prefix + f"Required initialized database is missing or invalid: {owner}"
        with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
            if fault == "malformed":
                with self.assertRaises(sqlite3.DatabaseError):
                    db.execute("PRAGMA quick_check(1)").fetchall()
            else:
                self.assertEqual(db.execute("PRAGMA quick_check(1)").fetchall(), [("ok",)])
                self.assertFalse(db.execute("SELECT name FROM sqlite_schema WHERE name=?", (OWNERS[owner],)).fetchall())
                prefix += f"Could not verify expected table {OWNERS[owner]}\n"
        return 1, prefix + f"Database failed read-only startup verification: {owner}"

    def recover(self, mode, workspace, case):
        self.recovered.append(mode)
        for name, expected in self.sealed.items():
            self.assertEqual(main_images(workspace)[name]["sha256"], expected["sha256"])
        return {"scope": "mocked recovery callback"}

    def assert_original(self):
        self.assertEqual(main_images(self.workspace), self.original)
        self.assertEqual({name: image(self.seal / name) for name in snapshot_mapping()}, self.sealed)

    def test_complete_plan_and_original_preserved(self):
        base = self.root / "cases"
        self.assertEqual(run_refusals(base, self.seal, self.workspace, self.launch, self.recover), 30)
        self.assertEqual(self.recovered, list(MODES))
        self.assert_original()
        records = [json.loads(line) for line in (base / "native-refusal.jsonl").read_text().splitlines()]
        self.assertEqual([tuple(r["case"]) for r in records if r["status"] == "case-passed"], list(fault_plan()))
        self.assertEqual(records[-1], {"status": "passed", "completed": 30, "expected": 30})

    def test_write_or_wrong_exit_refuses_and_restores(self):
        def writer(mode, workspace):
            code, log = self.launch(mode, workspace)
            (workspace / "R2" / "r2_memory.db").write_bytes(b"unexpected replacement")
            return code, log
        base = self.root / "failed"
        with self.assertRaises(AssertionError):
            run_refusals(base, self.seal, self.workspace, writer)
        self.assert_original()
        self.assertTrue((base / "original-workspace-interrupted").is_dir())
        self.assertIn('"completed": 0', (base / "native-refusal.jsonl").read_text().splitlines()[-1])

    def test_wrong_diagnostic_not_success(self):
        for fault in FAULTS:
            self.assertFalse(refusal_diagnostic("r2_memory.db", fault, "unrelated process failure"))
        self.assertFalse(refusal_diagnostic("r2_memory.db", "missing", "R2-3PO ONLINE\n"
            "could not verify the established database set\nRequired initialized database is missing or invalid: r2_memory.db"))
        base = self.root / "wrong"
        with self.assertRaises(AssertionError):
            run_refusals(base, self.seal, self.workspace, lambda *_: (1, "unrelated process failure"))
        self.assert_original()


if __name__ == "__main__":
    unittest.main()
