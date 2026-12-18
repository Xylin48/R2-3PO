"""Detached fixture orchestration tests; no R2 core or actual catalog acceptance."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import r2_cognitive_migration_closure as closure

from r2_cognitive_migration_closure import (FAULTS, MODES, OWNERS, fault_plan, image,
    main_images, materialize, refusal_diagnostic, run_refusals, snapshot_mapping,
    ROLES, WITNESS, derived_fault_plan, derived_images, run_derived_refusals,
    fresh_plan, run_fresh_installations)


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

    def test_fresh_installations_start_empty_and_preserve_legacy(self):
        seen = []
        def exercise(label, binary, opted, attached, workspace, case):
            self.assertFalse(any(workspace.iterdir()))
            self.assertEqual((label, binary, opted, attached), fresh_plan()[len(seen)])
            for name, relative in snapshot_mapping().items():
                if name.startswith("Cognitive/") and not attached:
                    continue
                if name == WITNESS and binary != "new-on":
                    continue
                if name == WITNESS and not attached:
                    continue
                path = workspace / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(label.encode())
            seen.append(label)
            return {"scope": "controlled callback"}
        base = self.root / "fresh"
        self.assertEqual(run_fresh_installations(base, self.workspace, exercise), 5)
        self.assertEqual(seen, [entry[0] for entry in fresh_plan()])
        self.assert_original()
        for label in seen:
            self.assertTrue((base / label / "workspace" / "R2/r2_memory.db").is_file())
        records = [json.loads(line) for line in (base / "fresh-installation.jsonl").read_text().splitlines()]
        self.assertEqual(records[-1], {"status": "passed", "completed": 5, "expected": 5})

    def test_fresh_failure_retains_private_artifacts_and_legacy(self):
        def exercise(label, binary, opted, attached, workspace, case):
            (workspace / "unexpected").write_bytes(b"partial installation")
            raise RuntimeError("interrupted first install")
        base = self.root / "fresh-failed"
        with self.assertRaisesRegex(RuntimeError, "interrupted first install"):
            run_fresh_installations(base, self.workspace, exercise)
        self.assert_original()
        self.assertEqual((base / "original-workspace-interrupted/unexpected").read_bytes(),
                         b"partial installation")
        self.assertEqual(json.loads((base / "fresh-installation.jsonl").read_text().splitlines()[-1])["completed"], 0)

    def test_complete_initialization_receipt_is_retained_with_refusals(self):
        base = self.root / "complete-receipt"
        base.mkdir()
        fresh = {"installations": len(fresh_plan()), "executable_starts": 2 * len(fresh_plan())}
        seal = {"status": "verified"}
        catalog = {"original_runtime_source_comparison": {"status": "matched"},
                   "native_catalog_completeness": {"status": "complete"}}
        module = SimpleNamespace(audit=SimpleNamespace(verify_snapshot_manifest=lambda path: seal))
        with (patch.dict(sys.modules, {"r2_cognitive_topology_report": module}),
              patch.object(closure, "seal_initialized", return_value=(self.seal, seal)),
              patch.object(closure, "capture_initialized_catalog", return_value=catalog),
              patch.object(closure, "run_refusals", return_value=len(fault_plan())),
              patch.object(closure, "run_derived_refusals", return_value=len(derived_fault_plan()))):
            result = closure.run_closure(base, self.workspace, {}, None, recover=self.recover,
                derived_callbacks=(None, None, None), fresh_installations=fresh, legacy_duplicates={42, 41})
        self.assertEqual(json.loads((base / "migration-closure.json").read_text()), result)
        self.assertEqual(result["fresh_installations"], fresh)
        self.assertEqual(result["legacy_duplicate_events"], [41, 42])
        self.assertIs(result["disabled_history_reconciled"], True)
        self.assertEqual(result["native_refusal_cases"], len(fault_plan()))
        self.assertEqual(result["derived_refusal_cases"], len(derived_fault_plan()))
        self.assert_original()

    def test_incomplete_initialization_receipt_rejected_before_snapshot(self):
        for fresh, duplicates in (
                ({"installations": 4, "executable_starts": 8}, [1, 2]),
                ({"installations": 5, "executable_starts": 9}, [1, 2]),
                ({"installations": 5, "executable_starts": 10}, [1, 1]),
                ({"installations": 5, "executable_starts": 10}, [False, 2]),
                (None, [1, 2])):
            with self.subTest(fresh=fresh, duplicates=duplicates), patch.object(closure, "seal_initialized") as snapshot:
                with self.assertRaises(ValueError):
                    closure.run_closure(self.root, self.workspace, {}, None,
                                        fresh_installations=fresh, legacy_duplicates=duplicates)
                snapshot.assert_not_called()

    def test_complete_plan_and_original_preserved(self):
        base = self.root / "cases"
        name = "compatibility-prior-action.txt"
        original = self.workspace / name
        original.write_bytes(b"prior native action\n")
        saved = image(original)
        self.assertEqual(run_refusals(base, self.seal, self.workspace, self.launch, self.recover,
                                      action_files=(name,)), 30)
        self.assertEqual(self.recovered, list(MODES))
        self.assert_original()
        self.assertEqual(image(original), saved)
        records = [json.loads(line) for line in (base / "native-refusal.jsonl").read_text().splitlines()]
        self.assertEqual([tuple(r["case"]) for r in records if r["status"] == "case-passed"], list(fault_plan()))
        for record in records[1:-1]:
            retained = record["preserved_actions"][name]
            self.assertEqual(retained["sha256"], saved["sha256"])
            self.assertNotEqual((retained["device"], retained["inode"]), (saved["device"], saved["inode"]))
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


    def test_derived_refusal_matrix_restores_exact_roles_and_retains_native_writes(self):
        plan = derived_fault_plan()
        self.assertEqual(len(plan), 24)
        self.assertEqual(len(set(plan)), 24)
        seen = []

        def capture(workspace):
            return derived_images(workspace)

        def exercise(label, binary, opted, workspace, case, baseline):
            expected = plan[len(seen)]
            self.assertEqual((label, binary, opted), expected[:3])
            fault, roles = expected[3:]
            for role in ROLES:
                path = workspace / f"cognitive-{role}.db"
                if role not in roles:
                    self.assertEqual(image(path), baseline[f"Cognitive/{role}.db"])
                elif fault == "missing":
                    self.assertFalse(path.exists())
                else:
                    self.assertEqual(image(path)["size"], 0)
            self.assertEqual(image(workspace / "R2" / WITNESS), baseline[WITNESS])
            with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db, db:
                db.execute("INSERT INTO memories(value) VALUES (?)", (case.name,))
            return {"marker": case.name}

        def reconcile(workspace, case, baseline, native):
            self.assertEqual(derived_images(workspace), baseline)
            with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
                self.assertEqual(db.execute("SELECT value FROM memories WHERE value=?", (native["marker"],)).fetchall(),
                                 [(case.name,)])
            seen.append(plan[len(seen)])
            return {"scope": "mocked reconciliation"}

        base = self.root / "derived"
        self.assertEqual(run_derived_refusals(base, self.seal, self.workspace, capture, exercise, reconcile), 24)
        self.assertEqual(seen, list(plan))
        self.assert_original()
        records = [json.loads(line) for line in (base / "derived-refusal.jsonl").read_text().splitlines()]
        self.assertEqual(records[-1], {"status": "passed", "completed": 24, "expected": 24})
        self.assertEqual(len([r for r in records if r["status"] == "case-passed"]), 24)

    def test_derived_refusal_rejects_recreation_and_preserves_failed_artifact(self):
        def exercise(label, binary, opted, workspace, case, baseline):
            (workspace / "cognitive-workspace.db").write_bytes(b"unexpected replacement")
            return {}

        base = self.root / "derived-failure"
        with self.assertRaises(AssertionError):
            run_derived_refusals(base, self.seal, self.workspace, derived_images, exercise,
                                 lambda *args: self.fail("unexpected reconciliation"))
        self.assert_original()
        self.assertTrue((base / "original-workspace-interrupted" / "cognitive-workspace.db").is_file())
        self.assertEqual(json.loads((base / "derived-refusal.jsonl").read_text().splitlines()[-1])["completed"], 0)

    def test_derived_refusal_rejects_witness_or_durable_sidecar_change(self):
        def execute(workspace, mutation):
            mutation(workspace)
            return {}

        for name, mutation in (
                ("witness", lambda w: (w / "R2" / WITNESS).write_bytes(b"replacement")),
                ("wal", lambda w: (w / "cognitive-index.db-wal").write_bytes(b"unexpected writes")),
                ("pending", lambda w: (w / "R2" / (WITNESS + ".pending")).touch())):
            with self.subTest(name=name):
                with self.assertRaises(AssertionError):
                    run_derived_refusals(self.root / name, self.seal, self.workspace, derived_images,
                        lambda label, binary, opted, workspace, case, baseline: execute(workspace, mutation),
                        lambda *args: self.fail("unexpected reconciliation"))
                self.assert_original()



if __name__ == "__main__":
    unittest.main()
