"""Isolated two-file projection delivery tests; no full cognitive runtime."""
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_projection_experiment import TABLES, install_capture, transaction
from r2_cognitive_projection_experiment_test import BINDING, DIGEST, GEN, fixture
from r2_cognitive_projection_delivery_experiment import (
    KNOWLEDGE_APPLICATION_ID, RECEIPT, SOURCE_CURSOR, TARGET_CURSOR,
    acknowledge_next, caught_up, deliver_one, prepare_source, prepare_target, project_next,
    source_cursor, target_cursor,
)


def open_db(path):
    db = sqlite3.connect(path, isolation_level=None)
    db.execute('PRAGMA foreign_keys=ON')
    db.execute('PRAGMA recursive_triggers=ON')
    return db


class DeliveryTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.source_path = Path(self.tmp.name) / 'episodic.db'
        self.target_path = Path(self.tmp.name) / 'knowledge.db'
        self.source = open_db(self.source_path)
        self.target = open_db(self.target_path)
        original = fixture()
        try:
            original.execute('INSERT INTO ci_ref VALUES(1,?,2,7)', (GEN,))
            original.execute('INSERT INTO ci_owner_probe VALUES(2,1,1,?)', (GEN,))
            original.execute('INSERT INTO ci_source_revision VALUES(?,2,7,2,1,1,1,1,?)', (GEN, DIGEST))
            original.backup(self.source)
        finally:
            original.close()
        self.target.execute(f'PRAGMA application_id={KNOWLEDGE_APPLICATION_ID}')
        self.target.execute('PRAGMA user_version=1')
        for table in TABLES:
            sql, = self.source.execute('SELECT sql FROM sqlite_schema WHERE name=? AND type=\'table\'', (table,)).fetchone()
            self.target.execute(sql)
            self.target.executemany(f'INSERT INTO {table} VALUES({",".join("?" for _ in TABLES[table])})',
                                    self.source.execute(f'SELECT * FROM {table}'))
        install_capture(self.source, BINDING)
        self.delivery = prepare_source(self.source, BINDING, b'k' * 16)
        prepare_target(self.target, self.delivery)

    def tearDown(self):
        self.source.close()
        self.target.close()
        self.tmp.cleanup()

    def cursors(self):
        with transaction(self.source):
            source = source_cursor(self.source, self.delivery)
        with transaction(self.target):
            target = target_cursor(self.target, self.delivery)
        return source, target

    def test_restart_after_target_commit(self):
        self.target.executescript('''CREATE TABLE effects(n INTEGER); INSERT INTO effects VALUES(0);
            CREATE TRIGGER effect AFTER UPDATE ON ci_source_revision BEGIN UPDATE effects SET n=n+1; END;''')
        self.source.execute('UPDATE ci_source_revision SET observation=3')
        event = project_next(self.source, self.target, self.delivery)
        self.assertEqual(event.sequence, 1)
        self.assertEqual(self.cursors()[0][0], 0)
        self.assertEqual(self.cursors()[1], (1, event.digest))
        self.assertFalse(caught_up(self.source, self.target, self.delivery))
        self.source.close()
        self.target.close()
        self.source = open_db(self.source_path)
        self.target = open_db(self.target_path)
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.assertEqual(self.cursors(), ((1, event.digest), (1, event.digest)))
        self.assertEqual(self.target.execute('SELECT n FROM effects').fetchone(), (1,))
        self.assertFalse(deliver_one(self.source, self.target, self.delivery))
        self.assertTrue(caught_up(self.source, self.target, self.delivery))

    def test_receipt_failure_rolls_back_projection(self):
        self.source.execute('UPDATE ci_owner_probe SET observation=2,status=5')
        self.target.execute(f"CREATE TRIGGER deny BEFORE INSERT ON {RECEIPT} BEGIN SELECT RAISE(ABORT,'denied'); END")
        with self.assertRaises(sqlite3.IntegrityError):
            project_next(self.source, self.target, self.delivery)
        self.assertEqual(self.target.execute('SELECT observation,status FROM ci_owner_probe').fetchone(), (1, 1))
        self.assertEqual(self.cursors()[0][0], 0)
        self.assertEqual(self.cursors()[1][0], 0)
        self.target.execute('DROP TRIGGER deny')
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.assertEqual(self.target.execute('SELECT observation,status FROM ci_owner_probe').fetchone(), (2, 5))

    def test_ack_failure_preserves_destination(self):
        self.source.execute('INSERT INTO ci_ref VALUES(2,?,2,8)', (GEN,))
        self.source.execute(f"CREATE TRIGGER deny BEFORE UPDATE ON {SOURCE_CURSOR} BEGIN SELECT RAISE(ABORT,'denied'); END")
        with self.assertRaises(sqlite3.IntegrityError):
            deliver_one(self.source, self.target, self.delivery)
        self.assertEqual(self.cursors()[0][0], 0)
        self.assertEqual(self.cursors()[1][0], 1)
        self.source.execute('DROP TRIGGER deny')
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.assertEqual(self.target.execute('SELECT count(*) FROM ci_ref WHERE id=2').fetchone(), (1,))

    def test_before_image_and_early_ack(self):
        self.source.execute('UPDATE ci_ref SET native_id=8 WHERE id=1')
        with self.assertRaises(ValueError):
            acknowledge_next(self.source, self.target, self.delivery)
        self.target.execute('UPDATE ci_ref SET native_id=9 WHERE id=1')
        with self.assertRaises(ValueError):
            project_next(self.source, self.target, self.delivery)
        self.assertEqual(self.cursors()[0][0], 0)
        self.assertEqual(self.cursors()[1][0], 0)

    def test_destination_dependency_blocks_delete(self):
        self.target.executescript('CREATE TABLE dependency(ref INTEGER REFERENCES ci_ref(id)); INSERT INTO dependency VALUES(1)')
        self.source.execute('DELETE FROM ci_ref WHERE id=1')
        with self.assertRaises(sqlite3.IntegrityError):
            project_next(self.source, self.target, self.delivery)
        self.assertEqual(self.cursors()[0][0], 0)
        self.assertEqual(self.cursors()[1][0], 0)
        self.assertEqual(self.target.execute('SELECT id FROM ci_ref').fetchone(), (1,))

    def test_post_receipt_mutation_rolls_back(self):
        self.source.execute('UPDATE ci_ref SET native_id=8 WHERE id=1')
        self.target.execute(f"CREATE TRIGGER mutate AFTER INSERT ON {RECEIPT} BEGIN UPDATE ci_ref SET native_id=9; END")
        with self.assertRaises(ValueError):
            project_next(self.source, self.target, self.delivery)
        self.assertEqual(self.target.execute('SELECT native_id FROM ci_ref').fetchone(), (7,))
        self.assertEqual(self.cursors()[0][0], 0)
        self.assertEqual(self.cursors()[1][0], 0)

    def test_caught_up_requires_equal_rows(self):
        self.assertTrue(caught_up(self.source, self.target, self.delivery))
        self.target.execute('UPDATE ci_ref SET native_id=9')
        self.assertFalse(caught_up(self.source, self.target, self.delivery))

    def test_rewound_target_blocks_even_at_idle(self):
        self.source.execute('UPDATE ci_source_revision SET observation=3')
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.target.execute(f'DROP TRIGGER {RECEIPT}_delete_guard')
        self.target.execute(f'DELETE FROM {RECEIPT}')
        self.target.execute(f'UPDATE {TARGET_CURSOR} SET after_id=0,digest=?', (self.delivery.base,))
        with self.assertRaises(ValueError):
            project_next(self.source, self.target, self.delivery)


if __name__ == '__main__':
    unittest.main()
