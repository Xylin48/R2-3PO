from contextlib import closing
import hashlib
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_topology_inventory import schema_catalog, topology_catalog, index_partition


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


if __name__ == "__main__":
    unittest.main()
