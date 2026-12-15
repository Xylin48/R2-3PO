"""Exercise real split placement and publication with a synthetic 53-table catalog.

This is not the original C seed or an enrolled runtime set.
"""
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

import r2_cognitive_split_index_experiment as split
from r2_cognitive_topology_inventory import index_partition, schema_catalog, schema_catalog_tx


def create_index(path, journal):
    with closing(sqlite3.connect(path)) as db, db:
        assert db.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
        db.execute(f"PRAGMA application_id={split.INDEX_APPLICATION_ID}")
        db.execute("PRAGMA user_version=1")
        for name in sorted(split.EPISODIC):
            db.execute(f"CREATE TABLE {name}(id INTEGER PRIMARY KEY AUTOINCREMENT,payload TEXT)")
            db.execute(f"INSERT INTO {name} VALUES(1,'original')")
            db.execute(f"INSERT INTO {name} VALUES(11,'allocated')")
            db.execute(f"DELETE FROM {name} WHERE id=11")
        for i in range(38):
            fk = " REFERENCES ci_ref(id)" if i < 15 else ""
            db.execute(f"CREATE TABLE k{i:02}(id INTEGER PRIMARY KEY AUTOINCREMENT,ref INTEGER{fk},"
                       "payload TEXT,derived TEXT GENERATED ALWAYS AS (payload||'!') STORED)")
            db.execute(f"INSERT INTO k{i:02}(id,ref,payload) VALUES(1,1,'original')")
            db.execute(f"INSERT INTO k{i:02}(id,ref,payload) VALUES(21,1,'allocated')")
            db.execute(f"DELETE FROM k{i:02} WHERE id=21")
        for i in range(17):
            targets = [(5*i+j)%38 for j in range(5 if i < 11 else 4)]
            body = " ".join(f"INSERT INTO k{n:02}(ref,payload) VALUES(new.id,'trigger');" for n in targets)
            db.execute(f"CREATE TRIGGER mirror_{i:02} AFTER INSERT ON ci_ref BEGIN {body} END")
        db.execute("CREATE TRIGGER episode_local AFTER UPDATE ON ci_episode BEGIN SELECT new.id; END")
        db.execute("CREATE TRIGGER knowledge_local AFTER UPDATE ON k00 BEGIN SELECT new.id; END")


class SplitAssemblyTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="r2-split-assembly-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.index = self.root / "index.db"
        self.output = self.root / "split"
        create_index(self.index, "DELETE")

    def unchanged(self, original):
        self.assertEqual(self.index.read_bytes(), original)
        self.assertEqual(list(self.root.glob(".r2-layout-*")), [])

    def test_complete_pair_uses_real_placement_and_copy(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal):
                with closing(sqlite3.connect(self.index)) as db:
                    self.assertEqual(db.execute(f"PRAGMA journal_mode={journal}").fetchone(), (journal.lower(),))
                original = self.index.read_bytes()
                catalog = schema_catalog(self.index)
                partition = index_partition(catalog, set(catalog["tables"]) - split.EPISODIC)
                self.assertEqual(len(partition["cross_file_foreign_keys"]), 15)
                self.assertEqual(len(partition["cross_file_trigger_accesses"]), 79)
                self.assertEqual(len({edge["source"] for edge in partition["cross_file_trigger_accesses"]}), 17)
                output = self.root / journal.lower()
                report = split.assemble_index(self.index, output)
                self.assertEqual({p.name for p in output.iterdir()}, {"episodic.db", "knowledge.db"})
                tables, triggers = split.placement(catalog)
                with closing(sqlite3.connect(self.index)) as source:
                    for role, (path, seal) in report.items():
                        self.assertEqual(path, output / f"{role}.db")
                        with closing(sqlite3.connect(path)) as db:
                            self.assertEqual(split.split_catalog_digest(db), seal)
                            split.verify_placement(catalog, schema_catalog(path), role, tables[role], triggers)
                            for table in tables[role]:
                                self.assertEqual(split.compare_table_rows(source, db, table, table), 1)
                            self.assertEqual(split.sequence_rows(db), [row for row in split.sequence_rows(source) if row[0] in tables[role]])
                            self.assertFalse(db.execute("PRAGMA foreign_key_check").fetchall())
                    self.assertEqual(source.execute("SELECT count(*) FROM k00").fetchone(), (1,))
                self.unchanged(original)

    def test_second_role_failure_leaves_no_published_first_role(self):
        original = self.index.read_bytes()
        assemble = split.assemble_role
        seen = []
        def fail(source, target, catalog, tables, application):
            self.assertFalse(self.output.exists())
            seen.append(application)
            if application == split.KNOWLEDGE_APPLICATION_ID:
                raise ValueError("injected second role failure")
            return assemble(source, target, catalog, tables, application)
        with patch.object(split, "assemble_role", fail):
            with self.assertRaisesRegex(ValueError, "second role failure"):
                split.assemble_index(self.index, self.output)
        self.assertEqual(seen, [split.INDEX_APPLICATION_ID, split.KNOWLEDGE_APPLICATION_ID])
        self.assertFalse(self.output.exists())
        self.unchanged(original)

    def test_changed_closed_role_rejected_before_pair_publication(self):
        original = self.index.read_bytes()
        inspect = split.schema_catalog
        for sql, reason in (("UPDATE k00 SET payload='changed'", "copied rows differ"),
                            ("UPDATE sqlite_sequence SET seq=999 WHERE name='k00'", "allocation sequence differs")):
            with self.subTest(sql=sql):
                def inspect_role(path):
                    if path.name == "knowledge.db":
                        with closing(sqlite3.connect(path)) as db, db:
                            db.execute(sql)
                    return inspect(path)
                with patch.object(split, "schema_catalog", inspect_role):
                    with self.assertRaisesRegex(ValueError, reason):
                        split.assemble_index(self.index, self.output)
                self.assertFalse(self.output.exists())
                self.unchanged(original)

    def test_destination_appearing_late_is_not_replaced(self):
        original = self.index.read_bytes()
        verify = split.verify_assembled_role
        def late(*args):
            verify(*args)
            if args[1].name == "knowledge.db":
                self.output.mkdir()
                (self.output / "keep").write_bytes(b"unrelated")
        with patch.object(split, "verify_assembled_role", late):
            with self.assertRaises(FileExistsError):
                split.assemble_index(self.index, self.output)
        self.assertEqual(list(self.output.iterdir()), [self.output / "keep"])
        self.assertEqual((self.output / "keep").read_bytes(), b"unrelated")
        self.unchanged(original)

    def test_cooperating_source_and_destination_directory_locks(self):
        original = self.index.read_bytes()
        other = self.root / "other"
        other.mkdir()
        for held in (self.root, other):
            with split.audit._exclusive_native_directory(held):
                with self.assertRaisesRegex(OSError, "directory is in use"):
                    split.assemble_index(self.index, other / "split")
        self.assertFalse((other / "split").exists())
        split.assemble_index(self.index, other / "split")
        self.unchanged(original)

    def test_wal_source_changes_cannot_mix_role_snapshots(self):
        # Independent writer deliberately ignores the cooperative lease.
        # The reader must still see exactly one committed SQLite snapshot.
        with closing(sqlite3.connect(self.index)) as writer:
            self.assertEqual(writer.execute("PRAGMA journal_mode=WAL").fetchone(), ("wal",))
            assemble = split.assemble_role
            def change(source, target, catalog, tables, application):
                result = assemble(source, target, catalog, tables, application)
                if application == split.INDEX_APPLICATION_ID:
                    with writer:
                        writer.execute("UPDATE ci_ref SET payload='new'")
                        writer.execute("UPDATE k00 SET payload='new'")
                        writer.execute("CREATE TABLE after_snapshot(id INTEGER)")
                return result
            with patch.object(split, "assemble_role", change):
                report = split.assemble_index(self.index, self.output)
            self.assertEqual(writer.execute("SELECT payload FROM k00").fetchone(), ("new",))
            for role, (path, _) in report.items():
                with closing(sqlite3.connect(path)) as db:
                    self.assertEqual(db.execute("SELECT payload FROM ci_ref").fetchone(), ("original",))
                    self.assertFalse(db.execute("SELECT 1 FROM sqlite_schema WHERE name='after_snapshot'").fetchall())
                    if role == "knowledge":
                        self.assertEqual(db.execute("SELECT payload FROM k00").fetchone(), ("original",))
        self.assertEqual(list(self.root.glob(".r2-layout-*")), [])

    def test_catalog_snapshot_contract_and_temp_schema_rejection(self):
        with closing(sqlite3.connect(self.index)) as db:
            with self.assertRaisesRegex(ValueError, "owned query-only"):
                schema_catalog_tx(db)
            db.execute("CREATE TEMP TABLE ci_ref(id INTEGER)")
            db.execute("PRAGMA query_only=ON")
            db.execute("PRAGMA foreign_keys=ON")
            db.execute("BEGIN")
            with self.assertRaisesRegex(ValueError, "persistent main schema"):
                schema_catalog_tx(db)
            self.assertTrue(db.in_transaction)
            db.rollback()
        with closing(sqlite3.connect(self.index)) as db:
            db.execute("ATTACH ':memory:' AS extra")
            db.execute("PRAGMA query_only=ON")
            db.execute("PRAGMA foreign_keys=ON")
            db.execute("BEGIN")
            with self.assertRaisesRegex(ValueError, "persistent main schema"):
                schema_catalog_tx(db)
            db.rollback()
        self.assertEqual(len(schema_catalog(self.index)["tables"]), 53)

    def test_parent_sync_failure_retains_both_complete_roles(self):
        original = self.index.read_bytes()
        identity = self.root.stat()
        fsync = os.fsync
        def fail_parent(fd):
            info = os.fstat(fd)
            if (info.st_dev, info.st_ino) == (identity.st_dev, identity.st_ino):
                raise OSError("injected parent sync failure")
            return fsync(fd)
        with patch.object(split.os, "fsync", fail_parent):
            with self.assertRaisesRegex(OSError, "split published"):
                split.assemble_index(self.index, self.output)
        self.assertEqual({p.name for p in self.output.iterdir()}, {"episodic.db", "knowledge.db"})
        for path in self.output.iterdir():
            with closing(sqlite3.connect(path)) as db:
                split.check_integrity(db)
        self.unchanged(original)


    def test_second_assembly_cannot_invalidate_first_role_readback(self):
        original = self.index.read_bytes()
        assemble = split.assemble_role
        def change(source, target, catalog, tables, application):
            seal = assemble(source, target, catalog, tables, application)
            if application == split.KNOWLEDGE_APPLICATION_ID:
                path = Path(target.execute("PRAGMA database_list").fetchone()[2]).parent / "episodic.db"
                with closing(sqlite3.connect(path)) as db, db:
                    db.execute("UPDATE ci_episode SET payload='unexpected'")
            return seal
        with patch.object(split, "assemble_role", change):
            with self.assertRaisesRegex(ValueError, "copied rows differ"):
                split.assemble_index(self.index, self.output)
        self.assertFalse(self.output.exists())
        self.unchanged(original)

    def test_builder_cannot_reseal_reordered_source_triggers(self):
        original = self.index.read_bytes()
        assemble = split.assemble_role
        def reorder(source, target, catalog, tables, application):
            seal = assemble(source, target, catalog, tables, application)
            if application == split.KNOWLEDGE_APPLICATION_ID:
                with target:
                    sql, = target.execute("SELECT sql FROM sqlite_schema WHERE name='mirror_00'").fetchone()
                    target.execute("DROP TRIGGER mirror_00")
                    target.execute(sql)
                return split.split_catalog_digest(target)
            return seal
        with patch.object(split, "assemble_role", reorder):
            with self.assertRaisesRegex(ValueError, "trigger order differs"):
                split.assemble_index(self.index, self.output)
        self.assertFalse(self.output.exists())
        self.unchanged(original)


if __name__ == "__main__":
    unittest.main()
