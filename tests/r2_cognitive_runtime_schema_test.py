from contextlib import closing
import hashlib
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_runtime_schema import APPLICATION_IDS, compare_runtime_inventory, declared_tables
from r2_cognitive_topology_inventory import identifier, topology_catalog


class RuntimeSourceInventory(unittest.TestCase):
    """Synthetic SQLite schema shells; the actual native initializers are not run."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.paths = {role: Path(self.temp.name) / (role + ".db") for role in APPLICATION_IDS}
        for role, tables in declared_tables().items():
            with closing(sqlite3.connect(self.paths[role])) as db:
                db.execute(f"PRAGMA application_id={APPLICATION_IDS[role]}")
                db.execute("PRAGMA user_version=1")
                for name in tables:
                    columns = "id INTEGER PRIMARY KEY"
                    if name == "ci_thread_dep":
                        columns += ",thread INTEGER REFERENCES CI_THREAD(id)"
                    db.execute(f"CREATE TABLE {identifier(name)}({columns})")
                if role == "workspace":
                    db.execute("CREATE TRIGGER copy_probe AFTER INSERT ON ci_thread "
                               "BEGIN INSERT INTO ci_thread_dep VALUES(new.id,new.id); END;")
                db.commit()

    def sql(self, role, sql):
        with closing(sqlite3.connect(self.paths[role])) as db:
            db.executescript(sql)

    def observed(self):
        actual = topology_catalog(self.paths)
        return actual, compare_runtime_inventory(actual)

    def test_declared_role_inventory_and_actual_read_only_catalog(self):
        before = {role: hashlib.sha256(path.read_bytes()).hexdigest() for role, path in self.paths.items()}
        actual, result = self.observed()
        self.assertEqual(result["status"], "matched")
        self.assertEqual({role: v["actual_table_count"] for role, v in result["roles"].items()},
                         {"workspace": 45, "queue": 4, "index": 53})
        self.assertEqual(len(result["source_table_name_collisions"]), 9)
        self.assertTrue(all(set(roles) == {"workspace", "index"}
                            for roles in result["source_table_name_collisions"].values()))
        self.assertEqual(len(actual["roles"]["workspace"]["foreign_keys"]), 1)
        self.assertIn({"source_kind": "trigger", "source": "copy_probe", "operation": "insert",
                       "target": "ci_thread_dep"}, actual["roles"]["workspace"]["compiled_accesses"])
        self.assertEqual(before, {role: hashlib.sha256(path.read_bytes()).hexdigest()
                                  for role, path in self.paths.items()})

    def test_missing_and_extra_table_retained(self):
        self.sql("queue", "DROP TABLE ci_formation_offer; CREATE TABLE unexpected(id INTEGER);")
        _, result = self.observed()
        self.assertEqual(result["status"], "different")
        self.assertEqual(result["roles"]["queue"]["missing"], ["ci_formation_offer"])
        self.assertEqual(result["roles"]["queue"]["extra"], ["unexpected"])

    def test_unexpected_cross_role_collision_retained(self):
        self.sql("queue", "CREATE TABLE ci_extended_manifest_v1(id INTEGER);")
        actual, result = self.observed()
        self.assertIn("original role-local table collisions differ", result["errors"])
        self.assertEqual(set(actual["table_name_collisions"]["ci_extended_manifest_v1"]),
                         {"workspace", "queue", "index"})

    def test_wrong_role_identity_or_schema_version_retained(self):
        self.sql("queue", "PRAGMA application_id=0;")
        self.sql("index", "PRAGMA user_version=2;")
        _, result = self.observed()
        self.assertIn("queue: application/schema version differs", result["errors"])
        self.assertIn("index: application/schema version differs", result["errors"])

    def test_unresolved_actual_foreign_key_and_trigger_are_not_matched(self):
        self.sql("workspace", "DROP TRIGGER copy_probe; DROP TABLE ci_thread_dep; "
                 "CREATE TABLE ci_thread_dep(id INTEGER PRIMARY KEY,thread REFERENCES missing(id)); "
                 "CREATE TRIGGER copy_probe AFTER INSERT ON ci_thread BEGIN INSERT INTO missing VALUES(new.id); END;")
        actual, result = self.observed()
        self.assertEqual(result["status"], "different")
        self.assertEqual(result["roles"]["workspace"]["unresolved_foreign_keys"][0]["target"], "missing")
        self.assertTrue(actual["roles"]["workspace"]["compile_failures"])
        self.assertIn("workspace: unresolved catalog dependencies", result["errors"])

    def test_missing_role_refused(self):
        actual = topology_catalog(self.paths)
        del actual["roles"]["index"]
        with self.assertRaises(ValueError):
            compare_runtime_inventory(actual)


if __name__ == "__main__":
    unittest.main()
