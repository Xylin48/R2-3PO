"""Exercise durable group boundaries and atomic transfer using SQLite files."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_projection_experiment import TABLES, install_capture, read_next, transaction
from r2_cognitive_projection_experiment_test import BINDING, DIGEST, GEN, fixture
from r2_cognitive_projection_delivery_experiment import KNOWLEDGE_APPLICATION_ID, prepare_source as prepare_rows
from r2_cognitive_projection_delivery_experiment_test import open_db
from r2_cognitive_projection_group_experiment import install_groups, read_group_tx, write_group
from r2_cognitive_projection_group_delivery_experiment import (
    RECEIPT, SOURCE, acknowledge_next, deliver_one, prepare_source, prepare_target,
    project_next, read_current, source_cursor, target_cursor,
)


class GroupTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.source_path = Path(temp.name) / 'episodic.db'
        self.target_path = Path(temp.name) / 'knowledge.db'
        self.source = open_db(self.source_path)
        self.addCleanup(self.source.close)
        self.target = open_db(self.target_path)
        self.addCleanup(self.target.close)
        with closing(fixture()) as original:
            original.execute('INSERT INTO ci_ref VALUES(1,?,2,7)', (GEN,))
            original.execute('INSERT INTO ci_owner_probe VALUES(2,1,1,?)', (GEN,))
            original.execute('INSERT INTO ci_source_revision VALUES(?,2,7,2,1,1,1,1,?)', (GEN, DIGEST))
            original.backup(self.source)
        self.target.execute(f'PRAGMA application_id={KNOWLEDGE_APPLICATION_ID}')
        self.target.execute('PRAGMA user_version=1')
        for table, columns in TABLES.items():
            sql, = self.source.execute(
                "SELECT sql FROM sqlite_schema WHERE name=? AND type='table'", (table,)).fetchone()
            self.target.execute(sql)
            self.target.executemany(f'INSERT INTO {table} VALUES({",".join("?" for _ in columns)})',
                                    self.source.execute(f'SELECT * FROM {table}'))
        install_capture(self.source, BINDING)
        install_groups(self.source, BINDING)
        self.delivery = prepare_source(self.source, BINDING, b'k' * 16)
        prepare_target(self.target, self.delivery)

    def write_two_rows(self, db):
        db.execute('UPDATE ci_owner_probe SET observation=2, status=5')
        db.execute('UPDATE ci_source_revision SET observation=3')

    def snapshot(self, db):
        return (db.execute('SELECT observation FROM ci_owner_probe').fetchone()[0],
                db.execute('SELECT observation FROM ci_source_revision').fetchone()[0])

    def test_grouping_uses_commit_bounds_and_order(self):
        first = write_group(self.source, BINDING, self.write_two_rows)
        second = write_group(self.source, BINDING, self.write_two_rows)
        self.assertEqual((first.first, first.last, second.first, second.last), (1, 2, 3, 4))
        self.assertEqual([event.entity for event in first.events], ['ci_owner_probe', 'ci_source_revision'])
        with transaction(self.source):
            self.assertEqual(read_group_tx(self.source, BINDING, 0), first)
            self.assertEqual(read_group_tx(self.source, BINDING, 2), second)
            with self.assertRaisesRegex(ValueError, 'inside'):
                read_group_tx(self.source, BINDING, 1)
        with self.assertRaisesRegex(ValueError, 'group delivery'):
            read_next(self.source, BINDING, 0)
        with self.assertRaisesRegex(ValueError, 'group delivery'):
            prepare_rows(self.source, BINDING, b'j' * 16)

    def test_source_rollback_discards_events_and_seal(self):
        def failing(db):
            self.write_two_rows(db)
            raise RuntimeError('injected source failure')

        with self.assertRaisesRegex(RuntimeError, 'injected'):
            write_group(self.source, BINDING, failing)
        self.assertEqual(self.snapshot(self.source), (1, 2))
        self.assertIsNone(write_group(self.source, BINDING, lambda db: db.execute('SELECT 1')))
        group = write_group(self.source, BINDING, self.write_two_rows)
        self.assertEqual((group.first, group.last), (1, 2))

    def test_ungrouped_write_and_premature_commit_fail(self):
        with self.assertRaisesRegex(sqlite3.IntegrityError, 'requires a transaction group'):
            self.write_two_rows(self.source)
        def early_commit(db):
            self.write_two_rows(db)
            db.commit()

        with self.assertRaisesRegex(sqlite3.IntegrityError, 'FOREIGN KEY'):
            write_group(self.source, BINDING, early_commit)
        self.assertEqual(self.snapshot(self.source), (1, 2))

    def test_later_member_failure_rolls_back_first_member(self):
        write_group(self.source, BINDING, self.write_two_rows)
        self.target.execute("""CREATE TRIGGER fail_member BEFORE UPDATE ON ci_source_revision
                               BEGIN SELECT RAISE(ABORT,'late member'); END""")
        with self.assertRaisesRegex(sqlite3.IntegrityError, 'late member'):
            project_next(self.source, self.target, self.delivery)
        self.assertEqual(self.snapshot(self.target), (1, 2))
        self.assertEqual(target_cursor(self.target, self.delivery), (0, self.delivery.base))
        self.target.execute('DROP TRIGGER fail_member')
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.assertEqual(self.snapshot(self.target), (2, 3))

    def test_receipt_failure_rolls_back_every_member(self):
        write_group(self.source, BINDING, self.write_two_rows)
        self.target.execute(f"""CREATE TRIGGER fail_receipt BEFORE INSERT ON {RECEIPT}
                                BEGIN SELECT RAISE(ABORT,'receipt refused'); END""")
        with self.assertRaisesRegex(sqlite3.IntegrityError, 'receipt refused'):
            deliver_one(self.source, self.target, self.delivery)
        self.assertEqual(self.snapshot(self.target), (1, 2))
        self.assertEqual(target_cursor(self.target, self.delivery), (0, self.delivery.base))

    def test_repeated_key_and_restart_after_target_commit(self):
        self.target.executescript('''CREATE TABLE effects(n INTEGER);
            INSERT INTO effects VALUES(0);
            CREATE TRIGGER effect AFTER UPDATE ON ci_owner_probe
            BEGIN UPDATE effects SET n=n+1; END;''')
        def repeated(db):
            self.write_two_rows(db)
            db.execute('UPDATE ci_owner_probe SET observation=3')

        group = write_group(self.source, BINDING, repeated)
        with self.assertRaisesRegex(ValueError, 'receipt not committed'):
            acknowledge_next(self.source, self.target, self.delivery)
        self.assertEqual(project_next(self.source, self.target, self.delivery), group)
        with transaction(self.source):
            self.assertEqual(source_cursor(self.source, self.delivery), (0, self.delivery.base))
        self.source.close()
        self.target.close()
        with closing(open_db(self.source_path)) as source, closing(open_db(self.target_path)) as target:
            self.assertEqual(project_next(source, target, self.delivery), group)
            self.assertTrue(deliver_one(source, target, self.delivery))
            self.assertEqual(self.snapshot(target), (3, 3))
            self.assertEqual(target.execute('SELECT n FROM effects').fetchone(), (2,))
            with transaction(source):
                self.assertEqual(source_cursor(source, self.delivery), (3, group.digest))
            self.assertFalse(deliver_one(source, target, self.delivery))

    def test_ack_failure_leaves_only_complete_group_visible(self):
        group = write_group(self.source, BINDING, self.write_two_rows)
        self.source.execute(f"""CREATE TRIGGER fail_ack BEFORE UPDATE ON {SOURCE}
                                BEGIN SELECT RAISE(ABORT,'ack refused'); END""")
        with closing(open_db(self.target_path)) as observer:
            self.assertEqual(self.snapshot(observer), (1, 2))
            with self.assertRaisesRegex(sqlite3.IntegrityError, 'ack refused'):
                deliver_one(self.source, self.target, self.delivery)
            self.assertEqual(self.snapshot(observer), (2, 3))
        self.assertEqual(target_cursor(self.target, self.delivery), (group.last, group.digest))
        self.source.execute('DROP TRIGGER fail_ack')
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))

    def test_savepoint_rewind_keeps_only_committed_members(self):
        def using_savepoint(db):
            db.execute('UPDATE ci_owner_probe SET observation=2')
            db.execute('SAVEPOINT nested')
            db.execute('UPDATE ci_source_revision SET observation=3')
            db.execute('ROLLBACK TO nested')
            db.execute('RELEASE nested')
            db.execute('UPDATE ci_owner_probe SET observation=3')

        group = write_group(self.source, BINDING, using_savepoint)
        self.assertEqual([event.sequence for event in group.events], [1, 2])
        self.assertEqual([event.entity for event in group.events], ['ci_owner_probe'] * 2)
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.assertEqual(self.snapshot(self.target), (3, 2))

    def test_reader_sees_no_partially_applied_group(self):
        observations = []
        with closing(open_db(self.target_path)) as observer:
            def observe():
                observations.append(self.snapshot(observer))
                return 0

            self.target.create_function('observe', 0, observe)
            self.target.execute("""CREATE TRIGGER observe_member AFTER UPDATE ON ci_owner_probe
                                   BEGIN SELECT observe(); END""")
            write_group(self.source, BINDING, self.write_two_rows)
            self.assertTrue(deliver_one(self.source, self.target, self.delivery))
            self.assertEqual(observations, [(1, 2)])
            self.assertEqual(self.snapshot(observer), (2, 3))

    def test_current_reader_fences_new_source_writes(self):
        with closing(open_db(self.target_path)) as observer, closing(open_db(self.source_path)) as writer:
            observer.execute('PRAGMA query_only=ON')
            writer.execute('PRAGMA busy_timeout=0')

            def read(db):
                with self.assertRaisesRegex(sqlite3.OperationalError, 'locked'):
                    write_group(writer, BINDING, self.write_two_rows)
                return self.snapshot(db)

            write_group(self.source, BINDING, self.write_two_rows)
            with self.assertRaisesRegex(ValueError, 'unacknowledged'):
                read_current(self.source, observer, self.delivery, read)
            project_next(self.source, self.target, self.delivery)
            with self.assertRaisesRegex(ValueError, 'unacknowledged'):
                read_current(self.source, observer, self.delivery, read)
            self.assertTrue(acknowledge_next(self.source, self.target, self.delivery))
            self.assertEqual(read_current(self.source, observer, self.delivery, read), (2, 3))
            self.target.execute('UPDATE ci_owner_probe SET observation=9')
            with self.assertRaisesRegex(ValueError, 'not current'):
                read_current(self.source, observer, self.delivery, read)


if __name__ == '__main__':
    unittest.main()
