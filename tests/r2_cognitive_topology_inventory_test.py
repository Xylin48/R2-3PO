from contextlib import closing
import fcntl
import hashlib
import os
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

from r2_cognitive_topology_inventory import schema_catalog, topology_catalog, index_partition
from r2_cognitive_topology_report import (verified_topology_catalog, audit,
    native_catalog_completeness, catalog_exit_status, main as report_main)


class TopologyTest(unittest.TestCase):
    def create(self, path, sql):
        with closing(sqlite3.connect(path)) as db, db:
            db.executescript(sql)

    def test_real_fk_and_trigger_dependencies_without_writes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "index.db"
            self.create(path, """
                PRAGMA application_id=1379021641;
                CREATE TABLE ci_ref(id INTEGER PRIMARY KEY, revision INTEGER);
                CREATE TABLE ci_candidate(id INTEGER PRIMARY KEY, ref INTEGER REFERENCES ci_ref(id));
                CREATE TABLE ci_history(id INTEGER PRIMARY KEY, revision INTEGER);
                CREATE TRIGGER cross_insert AFTER INSERT ON ci_candidate BEGIN
                    INSERT INTO ci_history VALUES(new.id,1); END;
                CREATE TRIGGER cross_update AFTER UPDATE OF revision ON ci_ref BEGIN
                    UPDATE ci_candidate SET ref=new.id WHERE ref=old.id; END;
                CREATE TRIGGER cross_delete AFTER DELETE ON ci_candidate BEGIN
                    DELETE FROM ci_history WHERE id=old.id; END;
                CREATE VIEW ci_summary AS SELECT id FROM ci_candidate;
                INSERT INTO ci_ref VALUES(1,1);
            """)
            before = hashlib.sha256(path.read_bytes()).hexdigest()
            catalog = schema_catalog(path)
            self.assertFalse(catalog["compile_failures"], catalog["compile_failures"])
            self.assertEqual(catalog["application_id"], 1379021641)
            self.assertEqual(catalog["foreign_keys"][0]["target"], "ci_ref")
            split = index_partition(catalog, {"ci_candidate"})
            self.assertEqual(len(split["cross_file_foreign_keys"]), 1)
            self.assertIn(("cross_insert", "insert", "ci_history"),
                          {(x["source"], x["operation"], x["target"]) for x in split["cross_file_trigger_accesses"]})
            self.assertIn(("cross_update", "update", "ci_candidate"),
                          {(x["source"], x["operation"], x["target"]) for x in split["cross_file_trigger_accesses"]})
            self.assertIn(("cross_delete", "delete", "ci_history"),
                          {(x["source"], x["operation"], x["target"]) for x in split["cross_file_trigger_accesses"]})
            self.assertTrue(split["requires_explicit_cross_store_contract"])
            self.assertFalse(split["production_equivalence_proven"])
            self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(), before)
            with closing(sqlite3.connect(path)) as db:
                self.assertEqual(db.execute("SELECT * FROM ci_ref").fetchall(), [(1,1)])
                self.assertEqual(db.execute("SELECT * FROM ci_history").fetchall(), [])
            for bad in (set(), {"absent"}, set(catalog["tables"])):
                with self.assertRaises(ValueError):
                    index_partition(catalog, bad)

    def test_role_application_id_conflict_and_name_collision(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = {role: root / (role + ".db") for role in ("workspace", "queue", "index")}
            for i, (role, path) in enumerate(paths.items(), 1):
                self.create(path, f"PRAGMA application_id={i}; CREATE TABLE shared(id INTEGER PRIMARY KEY);")
            report = topology_catalog(paths)
            self.assertTrue(report["single_file_application_id_conflict"])
            self.assertEqual(report["table_name_collisions"], {"shared": ["workspace", "queue", "index"]})
            with self.assertRaises(ValueError):
                topology_catalog({"index": paths["index"]})

    def test_case_insensitive_shared_namespace_and_independent_triggers(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = {role: root / (role + ".db") for role in ("workspace", "queue", "index")}
            self.create(paths["workspace"], """
                PRAGMA user_version=1;
                CREATE TABLE Shared(id INTEGER);
                CREATE INDEX collision ON Shared(id);
                CREATE TRIGGER separate AFTER INSERT ON Shared BEGIN SELECT 1; END;
                CREATE TRIGGER same_trigger AFTER DELETE ON Shared BEGIN SELECT 1; END;
            """)
            self.create(paths["queue"], """
                PRAGMA user_version=2;
                CREATE TABLE shared(id INTEGER);
                CREATE VIEW COLLISION AS SELECT id FROM shared;
                CREATE TABLE separate(id INTEGER);
                CREATE TRIGGER SAME_TRIGGER AFTER DELETE ON shared BEGIN SELECT 1; END;
            """)
            self.create(paths["index"], "CREATE TABLE other(id INTEGER);")
            report = topology_catalog(paths)
            self.assertTrue(report["single_file_user_version_conflict"])
            self.assertEqual(report["table_name_collisions"], {"shared": ["workspace", "queue"]})
            collisions = report["schema_object_name_collisions"]
            self.assertEqual(set(collisions), {"relation:shared", "relation:collision", "trigger:same_trigger"})
            self.assertEqual({item["type"] for item in collisions["relation:collision"]}, {"view", "index"})
            self.assertNotIn("relation:separate", collisions)
            self.assertNotIn("trigger:separate", collisions)

    def test_transitive_view_placement_and_view_write_trigger(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "index.db"
            self.create(path, """
                CREATE TABLE Episodic(id INTEGER PRIMARY KEY);
                CREATE TABLE Knowledge(id INTEGER REFERENCES EPISODIC(id));
                CREATE VIEW local_view AS SELECT id FROM Knowledge;
                CREATE VIEW cross_view AS SELECT local_view.id FROM local_view JOIN Episodic USING(id);
                CREATE VIEW nested_cross AS SELECT id FROM cross_view;
                CREATE VIEW constant_view AS SELECT 1 AS id;
                CREATE TRIGGER view_write INSTEAD OF INSERT ON LOCAL_VIEW BEGIN
                    INSERT INTO Episodic VALUES(new.id); END;
                CREATE TRIGGER dormant AFTER UPDATE OF nonexistent ON Knowledge BEGIN
                    INSERT INTO Episodic VALUES(new.id); END;
            """)
            before = path.read_bytes()
            catalog = schema_catalog(path)
            self.assertFalse(catalog["compile_failures"], catalog["compile_failures"])
            self.assertIn({"type": "trigger", "name": "dormant"}, catalog["unobserved_schema_programs"])
            self.assertTrue(any(item["object"] == "local_view" and item["operation"] == "delete"
                                for item in catalog["unsupported_view_operations"]))
            result = index_partition(catalog, {"KNOWLEDGE"})
            self.assertEqual(result["partitions"]["knowledge"], ["Knowledge"])
            self.assertEqual(result["view_placements"], {"local_view": "knowledge"})
            self.assertEqual({item["view"] for item in result["cross_file_views"]}, {"cross_view", "nested_cross"})
            self.assertEqual({item["view"] for item in result["unresolved_views"]}, {"constant_view"})
            self.assertEqual(len(result["cross_file_foreign_keys"]), 1)
            self.assertFalse(result["unresolved_foreign_keys"])
            self.assertTrue(any(item["source"] == "view_write" and item["target"] == "Episodic"
                                for item in result["cross_file_trigger_accesses"]))
            self.assertTrue(result["requires_explicit_cross_store_contract"])
            self.assertFalse(result["production_equivalence_proven"])
            self.assertEqual(path.read_bytes(), before)

    def test_unresolved_foreign_key_and_schema_program_never_imply_safe_partition(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "index.db"
            self.create(path, """
                CREATE TABLE a(id INTEGER REFERENCES missing(id));
                CREATE TABLE b(id INTEGER);
                CREATE VIEW program AS SELECT id FROM b;
                CREATE TRIGGER program AFTER INSERT ON b BEGIN SELECT 1; END;
            """)
            catalog = schema_catalog(path)
            split = index_partition(catalog, {"b"})
            self.assertEqual(len(split["unresolved_foreign_keys"]), 1)
            self.assertTrue(catalog["unresolved_schema_accesses"])
            self.assertTrue(split["requires_explicit_cross_store_contract"])
            self.assertFalse(split["production_equivalence_proven"])

    def test_sealed_catalog_uses_leases_and_exact_manifest_identity(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            root = parent / "native"
            root.mkdir()
            paths = {name: root / Path(name).name for name in audit.COGNITIVE_DATABASES}
            for path in paths.values():
                self.create(path, "CREATE TABLE example(id INTEGER);")
            sealed = parent / "sealed"
            audit.create_snapshot_set(root, sealed, cognitive_paths=paths)
            before = audit.verify_snapshot_manifest(sealed)
            report = verified_topology_catalog(sealed)
            self.assertEqual(report["snapshot_manifest_sha256"], before["manifest_sha256"])
            for locked in (sealed, sealed / "Cognitive"):
                fd = os.open(locked, os.O_RDONLY | os.O_DIRECTORY)
                try:
                    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    with self.assertRaisesRegex(OSError, "directory is in use"):
                        verified_topology_catalog(sealed)
                finally:
                    os.close(fd)
            seal = sealed / audit.SNAPSHOT_MANIFEST
            original = seal.read_bytes()

            def reseal(paths):
                result = topology_catalog(paths)
                seal.write_bytes(original + b" ")
                return result

            # Even an equivalent JSON encoding is a different seal. This
            # simulates an external writer that ignores cooperating locks.
            with patch("r2_cognitive_topology_report.topology_catalog", side_effect=reseal):
                with self.assertRaisesRegex(ValueError, "snapshot changed"):
                    verified_topology_catalog(sealed)
            after = audit.verify_snapshot_manifest(sealed)
            self.assertEqual(after["status"], "verified")
            self.assertEqual(after["present"], before["present"])
            self.assertNotEqual(after["manifest_sha256"], before["manifest_sha256"])
            seal.write_bytes(original)
            self.assertEqual(verified_topology_catalog(sealed), report)

    def test_invalid_nested_view_is_reported_not_silently_placed(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "index.db"
            self.create(path, """
                CREATE TABLE a(id INTEGER);
                CREATE TABLE b(id INTEGER);
                CREATE VIEW broken AS SELECT id FROM nonexistent;
                CREATE VIEW dependent AS SELECT id FROM broken;
                CREATE TRIGGER write_broken INSTEAD OF INSERT ON broken BEGIN
                    INSERT INTO a VALUES(new.id); END;
            """)
            catalog = schema_catalog(path)
            split = index_partition(catalog, {"b"})
            self.assertTrue(catalog["compile_failures"])
            self.assertFalse(split["view_placements"])
            self.assertEqual({item["view"] for item in split["unresolved_views"]}, {"broken", "dependent"})
            self.assertTrue(split["requires_explicit_cross_store_contract"])

    def test_compilation_failure_not_equivalence(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "index.db"
            self.create(path, """CREATE TABLE a(id INTEGER); CREATE TABLE b(id INTEGER);
                CREATE TRIGGER missing AFTER INSERT ON a BEGIN
                    INSERT INTO b VALUES(not_available(new.id)); END;""")
            catalog = schema_catalog(path)
            self.assertTrue(any(x["object"] == "a" and x["operation"] == "insert"
                                for x in catalog["compile_failures"]))
            self.assertFalse(index_partition(catalog, {"b"})["production_equivalence_proven"])

    def test_native_catalog_completeness_reports_actual_missing_dependency(self):
        from r2_cognitive_native_installation_receipt import OWNERS
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name, table in OWNERS.items():
                self.create(root / name, f"CREATE TABLE {table}(id INTEGER PRIMARY KEY);")
            def observe():
                return native_catalog_completeness({name: schema_catalog(root / name) for name in OWNERS}, OWNERS)
            complete = observe()
            self.assertEqual(complete["status"], "complete")
            self.assertEqual(set(complete["roles"]), set(OWNERS))
            with closing(sqlite3.connect(root / "r2_memory.db")) as db, db:
                db.executescript("CREATE TABLE broken(id INTEGER REFERENCES missing(id));"
                                 "CREATE VIEW invalid AS SELECT * FROM nonexistent;")
            incomplete = observe()
            self.assertEqual(incomplete["status"], "incomplete")
            self.assertEqual(incomplete["roles"]["r2_memory.db"]["status"], "incomplete")
            self.assertTrue(incomplete["roles"]["r2_memory.db"]["unresolved_foreign_keys"])
            self.assertTrue(incomplete["roles"]["r2_memory.db"]["compile_failures"])
            self.assertTrue(all(r["status"] == "complete" for n, r in incomplete["roles"].items()
                                if n != "r2_memory.db"))
            report = {"original_runtime_source_comparison": {"status": "matched"},
                      "native_catalog_completeness": incomplete}
            self.assertEqual(catalog_exit_status(report, compare_original=True), 0)
            self.assertEqual(catalog_exit_status(report, compare_original=True, include_native=True), 2)
            self.assertEqual(catalog_exit_status({"native_catalog_completeness": complete}, include_native=True), 0)
            with self.assertRaises(ValueError):
                native_catalog_completeness({}, OWNERS)

    def test_initializer_catalog_is_bound_to_current_source(self):
        from r2_cognitive_runtime_objects import source_receipt
        receipt = source_receipt(Path(__file__).resolve().parents[1])
        self.assertEqual(receipt["status"], "matched", receipt["differences"])

    def test_independent_catalog_cli_uses_explicit_candidate_and_native_scope(self):
        import io
        from contextlib import redirect_stdout, redirect_stderr
        report = {"original_runtime_source_comparison": {"status": "matched"},
                  "native_catalog_completeness": {"status": "incomplete"}}
        with patch("r2_cognitive_topology_report.verified_topology_catalog", return_value=report) as catalog:
            with redirect_stdout(io.StringIO()):
                self.assertEqual(report_main(["--snapshot", "/fixture/seal", "--compare-original-runtime",
                    "--source-root", "/fixture/candidate", "--include-native"]), 2)
            catalog.assert_called_once_with(Path("/fixture/seal"), [], compare_original=True,
                                            source_root=Path("/fixture/candidate"), include_native=True)
        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
            report_main(["--snapshot", "/fixture/seal", "--source-root", "/fixture/candidate"])
        self.assertEqual(error.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
