"""Isolated projection-capture seam; not full prepared-role acceptance.

Canonical row definitions below are the source shapes from
r2_ci_episode_sqlite.h, r2_ci_registry.h and r2_ci_revision.h. The full
prepared catalog, cross-file FK handling and destination replay are separate
integration gates.
"""
import sqlite3
import unittest
from r2_cognitive_projection_experiment import Binding, EVENT, install_capture, read_next

GEN = b'g' * 16
DIGEST = b'd' * 32
BINDING = Binding(*(bytes([n]) * 16 for n in range(1, 6)))


def fixture():
    db = sqlite3.connect(':memory:', isolation_level=None)
    db.executescript("""
        PRAGMA foreign_keys=ON;
        PRAGMA recursive_triggers=ON;
        PRAGMA application_id=1379021641;
        PRAGMA user_version=1;
        CREATE TABLE ci_runtime_set_v1(workspace BLOB,queue BLOB,target BLOB,journal BLOB);
        CREATE TABLE ci_consolidation_meta(id INTEGER PRIMARY KEY,token BLOB);
        CREATE TABLE ci_change_meta(id INTEGER PRIMARY KEY,token BLOB);
        CREATE TABLE ci_ref(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),
            owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 6),native_id INTEGER NOT NULL CHECK(native_id>0),
            UNIQUE(generation,owner,native_id));
        CREATE TABLE ci_owner_probe(
            owner INTEGER PRIMARY KEY CHECK(owner BETWEEN 1 AND 7),
            observation INTEGER NOT NULL CHECK(observation>0),
            status INTEGER NOT NULL CHECK(status IN(1,3,5,6)),
            generation BLOB CHECK(generation IS NULL OR (typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16))),
            CHECK(status<>1 OR generation IS NOT NULL));
        CREATE TABLE ci_source_revision(
            generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),
            owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),native_id INTEGER NOT NULL CHECK(native_id>0),
            observation INTEGER NOT NULL CHECK(observation>0),revision INTEGER NOT NULL CHECK(revision>=0 AND revision<=observation),
            status INTEGER NOT NULL CHECK(status BETWEEN 1 AND 6),known INTEGER NOT NULL CHECK(known IN(0,1,2)),
            format INTEGER NOT NULL CHECK(format=1),digest BLOB,
            CHECK((known=0 AND revision=0) OR (known<>0 AND revision>0)),
            CHECK((known=1 AND typeof(digest)='blob' AND length(digest)=32) OR (known<>1 AND digest IS NULL)),
            CHECK((status<>1 OR known=1) AND (status<>2 OR known=2)),
            PRIMARY KEY(generation,owner,native_id));
    """)
    db.execute('INSERT INTO ci_runtime_set_v1 VALUES(?,?,?,?)', BINDING.tokens()[:4])
    db.execute('INSERT INTO ci_consolidation_meta VALUES(1,?)', (BINDING.target,))
    db.execute('INSERT INTO ci_change_meta VALUES(1,?)', (BINDING.journal,))
    return db


class CaptureTest(unittest.TestCase):
    def setUp(self):
        self.db = fixture()
        install_capture(self.db, BINDING)

    def tearDown(self):
        self.db.close()

    def test_exact_rows_and_rewind(self):
        self.db.execute('INSERT INTO ci_ref VALUES(1,?,2,7)', (GEN,))
        self.db.execute('INSERT INTO ci_owner_probe VALUES(2,1,1,?)', (GEN,))
        self.db.execute('INSERT INTO ci_source_revision VALUES(?,2,7,2,1,1,1,1,?)', (GEN, DIGEST))
        self.db.execute('UPDATE ci_source_revision SET observation=3')
        self.db.execute('UPDATE ci_source_revision SET observation=2')
        self.db.execute('DELETE FROM ci_source_revision')
        self.db.execute('UPDATE ci_ref SET native_id=8')
        self.db.execute('DELETE FROM ci_owner_probe')
        self.db.execute('DELETE FROM ci_ref')
        events = [read_next(self.db, BINDING, i) for i in range(9)]
        self.assertEqual(events[0].after, (1, GEN, 2, 7))
        self.assertEqual(events[2].after, (GEN, 2, 7, 2, 1, 1, 1, 1, DIGEST))
        self.assertEqual(events[3].before[3], 2)
        self.assertEqual(events[3].after[3], 3)
        self.assertEqual(events[4].after[3], 2)
        self.assertIsNone(events[5].after)
        self.assertEqual(events[6].before[-1], 7)
        self.assertEqual(events[6].after[-1], 8)
        self.assertEqual(events[7].before, (2, 1, 1, GEN))
        self.assertEqual(events[8].before, (1, GEN, 2, 8))
        self.assertEqual(events[0], read_next(self.db, BINDING, 0))
        self.assertEqual(len({e.digest for e in events}), 9)
        self.assertIsNone(read_next(self.db, BINDING, 9))
        with self.assertRaises(ValueError):
            read_next(self.db, BINDING, 10)

    def test_rollback_and_replace(self):
        self.db.execute('BEGIN IMMEDIATE')
        self.db.execute('INSERT INTO ci_ref VALUES(1,?,2,7)', (GEN,))
        self.db.rollback()
        self.assertIsNone(read_next(self.db, BINDING, 0))
        self.db.execute('INSERT INTO ci_ref VALUES(1,?,2,7)', (GEN,))
        self.db.execute('INSERT OR REPLACE INTO ci_ref VALUES(2,?,2,7)', (GEN,))
        self.assertEqual(read_next(self.db, BINDING, 1).operation, 'delete')
        self.assertEqual(read_next(self.db, BINDING, 2).after, (2, GEN, 2, 7))
        self.assertIsNone(read_next(self.db, BINDING, 3))
        with self.assertRaises(sqlite3.IntegrityError):
            self.db.execute(f'DELETE FROM {EVENT}')

    def test_malformed_event_blocks_prefix(self):
        self.db.execute('INSERT INTO ci_ref VALUES(1,?,2,7.5)', (GEN,))
        with self.assertRaises(ValueError):
            read_next(self.db, BINDING, 0)
        self.assertFalse(self.db.in_transaction)

    def test_wrong_lineage_and_capture_program(self):
        wrong = Binding(*BINDING.tokens()[:4], b'x' * 16)
        with self.assertRaises(ValueError):
            read_next(self.db, wrong, 0)
        self.db.execute('DROP TRIGGER r2_ci_projection_ci_ref_insert_v1')
        with self.assertRaises(ValueError):
            read_next(self.db, BINDING, 0)
        self.assertFalse(self.db.in_transaction)

    def test_recursive_trigger_contract(self):
        self.db.execute('PRAGMA recursive_triggers=OFF')
        with self.assertRaises(ValueError):
            read_next(self.db, BINDING, 0)


if __name__ == '__main__':
    unittest.main()
