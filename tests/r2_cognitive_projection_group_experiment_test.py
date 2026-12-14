"""Exercise durable group boundaries and atomic transfer using SQLite files."""
from argparse import ArgumentParser
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_projection_experiment import Binding, TABLES, install_capture, read_next, transaction
from r2_cognitive_projection_experiment_test import BINDING, DIGEST, GEN, fixture
from r2_cognitive_projection_delivery_experiment import KNOWLEDGE_APPLICATION_ID, prepare_source as prepare_rows
from r2_cognitive_projection_delivery_experiment_test import open_db
from r2_cognitive_projection_group_experiment import (
    install_groups, read_group_tx, replace_reference, write_group,
)
from r2_cognitive_projection_group_delivery_experiment import (
    RECEIPT, SOURCE, acknowledge_next, deliver_one, prepare_source, prepare_target,
    project_next, read_current, source_cursor, target_cursor, write_current, write_reference_group,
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

    def test_reference_replace_preserves_statement_boundary_and_insert_trigger(self):
        for db in (self.source, self.target):
            db.executescript("""CREATE TABLE dependent(ref INTEGER NOT NULL REFERENCES ci_ref(id));
                INSERT INTO dependent VALUES(1);
                CREATE TABLE effects(n INTEGER); INSERT INTO effects VALUES(0);
                CREATE TRIGGER before_replace BEFORE INSERT ON ci_ref
                WHEN EXISTS(SELECT 1 FROM ci_ref WHERE id=new.id)
                BEGIN UPDATE effects SET n=n+1; END;""")
        def mutate(db):
            db.execute('UPDATE ci_owner_probe SET observation=2')
            replace_reference(db, 1, GEN, 2, 7)

        group = write_group(self.source, BINDING, mutate)
        self.assertEqual(group.reference_replacements, ((2, 3),))
        self.assertEqual([event.operation for event in group.events], ['update', 'delete', 'insert'])
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.assertEqual(self.target.execute('SELECT ref FROM dependent').fetchall(), [(1,)])
        self.assertEqual(self.target.execute('SELECT n FROM effects').fetchall(), [(1,)])

    def test_reference_replace_with_two_distinct_collisions(self):
        def mutate(db):
            db.execute('INSERT INTO ci_ref VALUES(2,?,2,8)', (GEN,))
            replace_reference(db, 1, GEN, 2, 8)

        group = write_group(self.source, BINDING, mutate)
        self.assertEqual(group.reference_replacements, ((2, 4),))
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.assertEqual(self.target.execute('SELECT id,native_id FROM ci_ref').fetchall(), [(1, 8)])

    def test_dependent_delete_refusal_keeps_source_and_target_unchanged(self):
        self.target.executescript('''CREATE TABLE dependent(ref INTEGER REFERENCES ci_ref(id));
            INSERT INTO dependent VALUES(1);''')
        def delete(db):
            db.execute('DELETE FROM ci_ref WHERE id=1')

        with self.assertRaisesRegex(sqlite3.IntegrityError, 'FOREIGN KEY'):
            write_reference_group(self.source, self.target, self.delivery, delete)
        for db in (self.source, self.target):
            self.assertEqual(db.execute('SELECT id FROM ci_ref').fetchall(), [(1,)])
        self.assertIsNone(project_next(self.source, self.target, self.delivery))

    def test_cascade_preview_is_discarded_until_normal_delivery(self):
        self.target.executescript('''CREATE TABLE dependent(ref INTEGER REFERENCES ci_ref(id) ON DELETE CASCADE);
            INSERT INTO dependent VALUES(1);''')
        group = write_reference_group(
            self.source, self.target, self.delivery, lambda db: db.execute('DELETE FROM ci_ref WHERE id=1'))
        self.assertEqual((group.first, group.last), (1, 1))
        self.assertEqual(self.source.execute('SELECT id FROM ci_ref').fetchall(), [])
        self.assertEqual(self.target.execute('SELECT ref FROM dependent').fetchall(), [(1,)])
        with self.assertRaisesRegex(ValueError, 'unacknowledged'):
            write_reference_group(self.source, self.target, self.delivery, self.write_two_rows)
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))
        self.assertEqual(self.target.execute('SELECT ref FROM dependent').fetchall(), [])

    def test_deferred_constraint_is_checked_before_source_commit(self):
        self.target.executescript('''CREATE TABLE dependent(ref INTEGER REFERENCES ci_ref(id)
            DEFERRABLE INITIALLY DEFERRED); INSERT INTO dependent VALUES(1);''')
        with self.assertRaisesRegex(ValueError, 'would violate target'):
            write_reference_group(
                self.source, self.target, self.delivery, lambda db: db.execute('DELETE FROM ci_ref WHERE id=1'))
        self.assertEqual(self.source.execute('SELECT id FROM ci_ref').fetchall(), [(1,)])
        self.assertIsNone(project_next(self.source, self.target, self.delivery))

    def test_target_writer_stays_excluded_through_source_commit(self):
        calls = []
        with closing(open_db(self.target_path)) as other:
            other.execute('PRAGMA busy_timeout=0')

            def before_commit(action, argument, *_):
                if action == sqlite3.SQLITE_TRANSACTION and argument == 'COMMIT':
                    try:
                        other.execute('BEGIN IMMEDIATE')
                    except sqlite3.OperationalError as error:
                        calls.append(str(error))
                    else:
                        other.rollback()
                return sqlite3.SQLITE_OK

            self.source.set_authorizer(before_commit)
            try:
                write_reference_group(
                    self.source, self.target, self.delivery,
                    lambda db: db.execute('UPDATE ci_ref SET native_id=8 WHERE id=1'))
            finally:
                self.source.set_authorizer(None)
            self.assertEqual(calls, ['database is locked'])
            other.execute('BEGIN IMMEDIATE')
            other.rollback()
        self.assertEqual(self.target.execute('SELECT native_id FROM ci_ref').fetchall(), [(7,)])
        self.assertTrue(deliver_one(self.source, self.target, self.delivery))


def exercise_prepared_index(index):
    """Compare the populated prepared index and the actual detached split."""
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest, open_role

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        uri = index.resolve().as_uri() + '?mode=ro'
        split = root / 'split'
        roles = assemble_index(index, split)
        expected_delivery = enroll_index(split, roles)
        delivery = load_manifest(split)
        if delivery != expected_delivery:
            raise ValueError('prepared split manifest did not survive reopen')
        with (closing(sqlite3.connect(uri, uri=True)) as original,
              closing(open_db(root / 'baseline')) as baseline,
              closing(open_role(split, 'episodic')) as source,
              closing(open_role(split, 'knowledge')) as target):
            original.backup(baseline)
            ref = baseline.execute(
                'SELECT id,generation,owner,native_id FROM ci_ref '
                'WHERE id IN (SELECT subject FROM ci_candidate) '
                'AND id IN (SELECT source FROM ci_inventory_source) ORDER BY id LIMIT 1').fetchone()
            if ref is None:
                raise ValueError('expected a populated prepared fixture with candidate and inventory references')
            ref_id, generation, owner, native_id = ref

            def refuse_delete(db):
                db.execute('DELETE FROM ci_ref WHERE id=?', (ref_id,))

            try:
                with transaction(baseline, True):
                    refuse_delete(baseline)
            except sqlite3.IntegrityError as error:
                if 'FOREIGN KEY' not in str(error):
                    raise
            else:
                raise ValueError('baseline accepted the expected forbidden reference deletion')
            try:
                write_reference_group(source, target, delivery, refuse_delete)
            except sqlite3.IntegrityError as error:
                if 'FOREIGN KEY' not in str(error) or project_next(source, target, delivery) is not None:
                    raise
            else:
                raise ValueError('prepared split accepted a forbidden reference deletion')

            def observe(db):
                db.execute('UPDATE ci_owner_probe SET observation=observation+2 WHERE owner=?', (owner,))
                args = generation, owner, native_id
                where = 'WHERE generation=? AND owner=? AND native_id=?'
                db.execute('UPDATE ci_source_revision SET observation=observation+2, revision=revision+1 '
                           + where, args)
                db.execute('UPDATE ci_source_revision SET observation=observation-1 ' + where, args)

            tables = ('ci_history_epoch', 'ci_history_epoch_barrier', 'ci_history_candidate_epoch',
                      'ci_inventory_extra_epoch', 'ci_extended_audit_epoch')

            def epochs(db):
                return {table: db.execute(f'SELECT * FROM {table} ORDER BY 1').fetchall() for table in tables}

            before = epochs(baseline)
            with transaction(baseline, True):
                observe(baseline)
                baseline.execute('INSERT OR REPLACE INTO ci_ref VALUES(?,?,?,?)', ref)
            write_reference_group(source, target, delivery, observe)
            if not deliver_one(source, target, delivery):
                raise ValueError('prepared observed revisions were not delivered')
            group = write_reference_group(source, target, delivery, lambda db: replace_reference(db, *ref))
            if group.reference_replacements != ((4, 5),) or not deliver_one(source, target, delivery):
                raise ValueError('prepared original REPLACE operation was not delivered')
            expected = epochs(baseline)
            if (expected == before or not expected['ci_inventory_extra_epoch'] or
                    epochs(target) != expected or
                    target.execute('PRAGMA foreign_key_check').fetchall()):
                raise ValueError('prepared history, inventory, audit or foreign-key state differs')
            projection_tables = (*TABLES, 'ci_inventory_source', 'ci_inventory_native_source')
            for table in projection_tables:
                expected_rows = baseline.execute(f'SELECT * FROM {table} ORDER BY 1,2').fetchall()
                stores = (source, target) if table in TABLES else (target,)
                if any(db.execute(f'SELECT * FROM {table} ORDER BY 1,2').fetchall() != expected_rows for db in stores):
                    raise ValueError(f'prepared projected or cascading membership differs: {table}')
            print('Prepared split matches the original FK refusal, invalidation and cascade witnesses.')


def exercise_split_binding(index):
    from dataclasses import replace
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest, open_role

    def expect_refusal(operation, message):
        try:
            operation()
        except ValueError as error:
            if message not in str(error):
                raise
        else:
            raise AssertionError(f"expected {message!r}")

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        first = root / 'first'
        second = root / 'second'
        checkpoint = root / 'checkpoint.db'
        roles = assemble_index(index, first)
        expect_refusal(lambda: load_manifest(first), 'missing')
        enroll_index(first, roles)
        enroll_index(second, assemble_index(index, second))
        delivery = load_manifest(first)
        with (closing(open_role(first, 'episodic')) as source,
              closing(open_role(first, 'knowledge')) as target,
              closing(open_role(second, 'knowledge')) as foreign):
            expect_refusal(lambda: project_next(source, foreign, delivery), 'placement differs')
            expect_refusal(lambda: project_next(target, source, delivery), 'placement differs')
            expect_refusal(lambda: project_next(source, target, replace(delivery, pair=None)), 'external placement')
            expect_refusal(lambda: write_group(source, delivery.binding, lambda db: None), 'external placement')
            with closing(sqlite3.connect(checkpoint)) as seed:
                target.backup(seed)
            target.execute('CREATE TABLE different_knowledge_catalog(id INTEGER)')
            expect_refusal(lambda: project_next(source, target, delivery), 'catalog differs')
            target.execute('DROP TABLE different_knowledge_catalog')
            write_reference_group(source, target, delivery, lambda db: db.execute(
                'UPDATE ci_owner_probe SET observation=observation+1 WHERE owner=(SELECT min(owner) FROM ci_owner_probe)'))
            if not deliver_one(source, target, delivery):
                raise AssertionError('expected a prepared source group')
        (first / 'knowledge.db').unlink()
        checkpoint.rename(first / 'knowledge.db')
        with (closing(open_role(first, 'episodic')) as source,
              closing(open_role(first, 'knowledge')) as restored):
            expect_refusal(lambda: project_next(source, restored, load_manifest(first)), 'cursor mismatch')
            from r2_cognitive_single_file import physical_catalog_digest
            name, ddl = restored.execute(
                "SELECT name,sql FROM main.sqlite_schema WHERE type='trigger' "
                "AND tbl_name='ci_source_revision' ORDER BY rowid LIMIT 1").fetchone()
            before = physical_catalog_digest(restored)
            restored.execute(f'DROP TRIGGER "{name}"')
            restored.execute(ddl)
            if physical_catalog_digest(restored) != before:
                raise AssertionError('trigger order fixture unexpectedly changed the sorted DDL')
            expect_refusal(lambda: project_next(source, restored, load_manifest(first)), 'catalog differs')
        print('Prepared split rejects foreign, swapped, restored, catalog-drifted and trigger-reordered roles.')


def exercise_knowledge_writer(index):
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest, open_role

    def denied(operation, exception, message):
        try:
            operation()
        except exception as error:
            if message not in str(error):
                raise
        else:
            raise AssertionError(f"expected {message!r}")

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory) / 'roles'
        enroll_index(root, assemble_index(index, root))
        delivery = load_manifest(root)
        with (closing(open_role(root, 'episodic')) as source,
              closing(open_role(root, 'knowledge')) as target,
              closing(open_role(root, 'episodic')) as competing_source):
            competing_source.execute('PRAGMA busy_timeout=0')
            candidate = """INSERT INTO ci_candidate(subject,object,predicate,scope)
                           SELECT subject,object,predicate,? FROM ci_candidate WHERE id=1"""

            def save(db):
                denied(lambda: competing_source.execute('BEGIN IMMEDIATE'), sqlite3.OperationalError, 'locked')
                return db.execute(candidate, ('verified knowledge write',)).lastrowid

            def forbidden(db):
                db.execute(candidate, ('rolled back mutation',))
                db.execute('UPDATE ci_ref SET native_id=100000 WHERE id=1')

            denied(lambda: target.execute('UPDATE ci_ref SET native_id=100000 WHERE id=1'),
                   sqlite3.OperationalError, 'r2_ci_apply_projection_v1')
            denied(lambda: write_current(source, target, delivery, forbidden),
                   sqlite3.DatabaseError, 'not authorized')
            denied(lambda: write_current(source, target, delivery, lambda db: db.commit()),
                   sqlite3.DatabaseError, 'not authorized')
            if target.execute("SELECT count(*) FROM ci_candidate WHERE scope='rolled back mutation'").fetchone() != (0,):
                raise AssertionError('denied mirror write leaked an earlier knowledge mutation')
            write_reference_group(source, target, delivery, lambda db: db.execute(
                'UPDATE ci_owner_probe SET observation=observation+1 WHERE owner=(SELECT min(owner) FROM ci_owner_probe)'))
            denied(lambda: write_current(source, target, delivery, save), ValueError, 'unacknowledged')
            project_next(source, target, delivery)
            denied(lambda: write_current(source, target, delivery, save), ValueError, 'unacknowledged')
            if not acknowledge_next(source, target, delivery):
                raise AssertionError('expected acknowledgement before knowledge write')
            candidate_id = write_current(source, target, delivery, save)
            if target.execute('SELECT scope FROM ci_candidate WHERE id=?', (candidate_id,)).fetchone() != (
                    'verified knowledge write',):
                raise AssertionError('fenced prepared knowledge mutation did not commit')
            denied(lambda: target.execute('DELETE FROM ci_ref WHERE id=1'), sqlite3.OperationalError,
                   'user-defined function')
        print('Prepared knowledge write waits for acknowledgement and cannot allocate projected identities.')


def load_fixture_extension(db, extension):
    db.enable_load_extension(True)
    try:
        db.load_extension(str(extension.resolve()))
    finally:
        db.enable_load_extension(False)


def exercise_native_reference(index, extension):
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest, open_role

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory) / 'roles'
        enroll_index(root, assemble_index(index, root))
        delivery = load_manifest(root)
        with (closing(open_role(root, 'episodic')) as source, closing(open_role(root, 'knowledge')) as target):
            load_fixture_extension(source, extension)
            load_fixture_extension(target, extension)
            generation, owner = source.execute('SELECT generation,owner FROM ci_ref WHERE owner=2 ORDER BY id LIMIT 1').fetchone()
            next_native = source.execute('SELECT max(native_id)+1 FROM ci_ref').fetchone()[0]
            key = (generation, owner, next_native)
            def allocate(db):
                return db.execute('SELECT r2_fixture_reference_allocate(?,?,?)', key).fetchone()[0]

            def lookup(db):
                return db.execute('SELECT r2_fixture_reference_read(?,?,?)', key).fetchone()[0]

            existing_ref, existing_generation, existing_owner, existing_native = target.execute(
                'SELECT id,generation,owner,native_id FROM ci_ref WHERE owner=2 ORDER BY id LIMIT 1').fetchone()
            def create_candidate(db):
                return db.execute('SELECT r2_fixture_candidate_create(?,?,?,?,?,?)',
                                  (existing_generation, existing_owner, existing_native, *key)).fetchone()[0]

            try:
                write_current(source, target, delivery, create_candidate)
            except sqlite3.OperationalError as error:
                if 'projected candidate failed' not in str(error):
                    raise
            else:
                raise AssertionError('C candidate allocated a missing reference on knowledge')

            for db in (source, target):
                try:
                    allocate(db)
                except sqlite3.OperationalError as error:
                    if 'reference allocation failed' not in str(error):
                        raise
                else:
                    raise AssertionError('native allocation escaped the source group')
            def abort(db):
                allocate(db)
                raise RuntimeError('abort native allocation')

            try:
                write_reference_group(source, target, delivery, abort)
            except RuntimeError as error:
                if str(error) != 'abort native allocation':
                    raise
            else:
                raise AssertionError('expected native allocation rollback')
            if lookup(source) is not None or lookup(target) is not None:
                raise AssertionError('aborted C allocation survived')
            group = write_reference_group(source, target, delivery, allocate)
            ref = lookup(source)
            if len(group.events) != 1 or group.events[0].after != (ref, *key) or lookup(target) is not None:
                raise AssertionError('native source allocation did not capture its exact identity')
            if not deliver_one(source, target, delivery):
                raise AssertionError('expected C-allocated reference to deliver')
            target.execute('PRAGMA query_only=ON')
            if read_current(source, target, delivery, lookup) != ref:
                raise AssertionError('native knowledge lookup did not resolve the projected reference')
            target.execute('PRAGMA query_only=OFF')
            candidate = write_current(source, target, delivery, create_candidate)
            if (write_current(source, target, delivery, create_candidate) != candidate or
                    target.execute('SELECT subject,object FROM ci_candidate WHERE id=?', (candidate,)).fetchone()
                    != (existing_ref, ref)):
                raise AssertionError('C candidate did not retain projected endpoint IDs and idempotency')
            if write_reference_group(source, target, delivery, allocate) is not None or lookup(source) != ref:
                raise AssertionError('duplicate native reference allocated a new group or identity')

            record_key = source.execute(
                'SELECT generation,owner,native_id FROM ci_source_revision WHERE known=1 '
                'AND owner IN (SELECT owner FROM ci_owner_probe) ORDER BY owner,native_id LIMIT 1').fetchone()
            if record_key is None:
                raise AssertionError('expected owner and revision in the prepared seed')

            def publish(db):
                db.execute('SELECT r2_fixture_owner_observe(?)', (record_key[1],)).fetchone()
                db.execute('SELECT r2_fixture_revision_observe(?,?,?)', record_key).fetchone()

            def observed(db):
                owner = db.execute('SELECT * FROM ci_owner_probe WHERE owner=?', (record_key[1],)).fetchone()
                revision = db.execute('SELECT * FROM ci_source_revision WHERE generation=? AND owner=? AND native_id=?',
                                      record_key).fetchone()
                return owner, revision

            def revision_receipt(db, key):
                return db.execute('SELECT observation,revision,digest FROM ci_source_revision '
                                  'WHERE generation=? AND owner=? AND native_id=?', key).fetchone()

            def classify(key, receipt, polarity):
                return write_current(source, target, delivery, lambda db: db.execute(
                    'SELECT r2_fixture_add_lineage(?,?,?,?,?,?,?,?)',
                    (candidate, *key, *receipt, polarity)).fetchone()[0])

            receipt = revision_receipt(target, record_key)
            if classify(record_key, (receipt[0]+1, *receipt[1:]), 1) != 1:
                raise AssertionError('classification used a future observation')
            if classify(record_key, receipt, 1) != 0 or classify(record_key, receipt, 1) != 0:
                raise AssertionError('current projected classification or replay failed')
            if target.execute('SELECT count(*) FROM ci_candidate_evidence WHERE candidate=?', (candidate,)).fetchone() != (1,):
                raise AssertionError('projected classification replay created a duplicate')

            before = observed(target)
            group = write_reference_group(source, target, delivery, publish)
            if (tuple(event.entity for event in group.events) != ('ci_owner_probe', 'ci_source_revision') or
                    observed(target) != before or not deliver_one(source, target, delivery) or
                    observed(source) != observed(target) or observed(target) == before):
                raise AssertionError('native owner and revision publishing did not project as one exact group')
            if classify(record_key, receipt, -1) != 1:
                raise AssertionError('superseded classification receipt was accepted')
            if classify(record_key, revision_receipt(target, record_key), -1) != 0:
                raise AssertionError('current replacement classification was refused')

            new_evidence = (*record_key[:2], next_native+1)
            write_reference_group(source, target, delivery, lambda db: db.execute(
                'INSERT INTO ci_source_revision SELECT generation,owner,?,observation,revision,status,known,format,digest '
                'FROM ci_source_revision WHERE generation=? AND owner=? AND native_id=?',
                (new_evidence[2], *record_key)))
            if not deliver_one(source, target, delivery):
                raise AssertionError('expected an observed revision without an allocated reference')
            new_receipt = revision_receipt(target, new_evidence)
            if classify(new_evidence, new_receipt, 1) != 1:
                raise AssertionError('classification allocated a missing mirror reference')
            def formation(offer, propose):
                return write_current(source, target, delivery, lambda db: db.execute(
                    'SELECT r2_fixture_formation_publish(?,?,?,?,?,?,?)',
                    (delivery.binding.queue, delivery.binding.target, new_evidence[0],
                     offer, existing_native, new_evidence[2], propose)).fetchone()[0])

            evidence_count = target.execute('SELECT count(*) FROM ci_candidate_evidence').fetchone()[0]
            if formation(701, True) != -1 or target.execute(
                    'SELECT count(*) FROM ci_formation_result WHERE offer=701').fetchone() != (0,):
                raise AssertionError('formation with a missing mirror endpoint wrote an outcome')
            write_reference_group(source, target, delivery, lambda db: db.execute(
                'SELECT r2_fixture_reference_allocate(?,?,?)', new_evidence).fetchone())
            if not deliver_one(source, target, delivery) or classify(new_evidence, new_receipt, 1) != 0:
                raise AssertionError('classification did not retry after source reference delivery')
            formed = formation(701, True)
            if formed<=0 or formation(701, True)!=formed or formation(702, False)!=0:
                raise AssertionError('projected formation did not preserve proposal, replay and deliberate null outcome')
            formed_ref = target.execute('SELECT id FROM ci_ref WHERE generation=? AND owner=? AND native_id=?',
                                        new_evidence).fetchone()[0]
            expected_observation = revision_receipt(target, (existing_generation, existing_owner, existing_native))
            retained_observation = max(expected_observation[0]-1, expected_observation[1])
            if (target.execute('SELECT subject,object FROM ci_candidate WHERE id=?', (formed,)).fetchone()
                    != (existing_ref, formed_ref) or target.execute(
                        'SELECT prior_observation FROM ci_formation_result WHERE offer=701').fetchone()
                    != (retained_observation,) or target.execute(
                        'SELECT offer FROM ci_candidate_cue WHERE candidate=1 AND source=?', (formed_ref,)).fetchall()
                    != [(701,)] or target.execute('SELECT count(*) FROM ci_candidate_evidence').fetchone()
                    != (evidence_count+1,)):
                raise AssertionError('formation lost a retained receipt, reference, cue or classification boundary')

            waiting_key = (*new_evidence[:2], new_evidence[2]+1)
            def historical_receipt(db, offer, turn):
                db.execute('INSERT INTO ci_formation_result '
                           'SELECT queue,?,generation,prior_id,?,prior_observation,prior_revision,prior_digest,'
                           'turn_observation,turn_revision,turn_digest,NULL,0,0,0,0 '
                           'FROM ci_formation_result WHERE queue=? AND offer=701', (offer, turn, delivery.binding.queue))

            write_current(source, target, delivery, lambda db: historical_receipt(db, 703, next_native))
            write_current(source, target, delivery, lambda db: historical_receipt(db, 704, waiting_key[2]))

            def select():
                return write_current(source, target, delivery, lambda db: db.execute(
                    'SELECT r2_fixture_cue_select()').fetchone()[0])

            def apply(candidate_id):
                return write_current(source, target, delivery, lambda db: db.execute(
                    'SELECT r2_fixture_cue_apply(?)', (candidate_id,)).fetchone()[0])

            def cues():
                return target.execute(
                    'SELECT offer FROM ci_candidate_cue WHERE candidate=1 ORDER BY offer').fetchall()

            def cursor():
                return target.execute(
                    'SELECT after_event FROM ci_cue_reconcile_candidate WHERE candidate=1').fetchone()

            before = cues(), cursor()
            if select() != 1:
                raise AssertionError('initial cue scheduling opportunity changed')
            try:
                apply(1)
            except sqlite3.OperationalError as error:
                if 'cue reference pending' not in str(error):
                    raise
            else:
                raise AssertionError('reconciliation advanced through an unallocated historical source')
            if (cues(), cursor()) != before or select() <= 1:
                raise AssertionError('failed candidate leaked a cue, advanced its event cursor or starved a later visit')

            write_reference_group(source, target, delivery, lambda db: db.execute(
                'SELECT r2_fixture_reference_allocate(?,?,?)', waiting_key).fetchone())
            if not deliver_one(source, target, delivery):
                raise AssertionError('expected the previously missing cue source to arrive')
            for _ in range(8):
                if select() == 1:
                    break
            else:
                raise AssertionError('reconciliation did not revisit the blocked candidate')
            if apply(1)!=4 or apply(1)!=0 or cues()!=[(701,), (703,), (704,)] or not cursor():
                raise AssertionError('reconciliation did not atomically materialize the original historical cues')
        print('Native classification, formation and reconciliation retain projected provenance and retry correctly.')


def advance_first_owner(db):
    db.execute('UPDATE ci_owner_probe SET observation=observation+1 WHERE owner=(SELECT min(owner) FROM ci_owner_probe)')


def interrupt_worker(root, point):
    import os
    import signal
    from r2_cognitive_split_index_experiment import load_manifest, open_role

    def stop():
        print(point, flush=True)
        os.kill(os.getpid(), signal.SIGKILL)

    delivery = load_manifest(root)
    with (closing(open_role(root, 'episodic')) as source, closing(open_role(root, 'knowledge')) as target):
        if point == 'inside-source':
            def staged(db):
                advance_first_owner(db)
                stop()

            write_reference_group(source, target, delivery, staged)
        elif point == 'before-target-commit':
            def before_commit(action, argument, *_):
                if action == sqlite3.SQLITE_TRANSACTION and argument == 'COMMIT':
                    stop()
                return sqlite3.SQLITE_OK

            target.set_authorizer(before_commit)
            project_next(source, target, delivery)
        elif point == 'after-target-commit':
            if project_next(source, target, delivery) is None:
                raise AssertionError('no pending group at interruption boundary')
            stop()
        raise AssertionError(f'interruption worker did not stop at {point}')


def exercise_interruption(index):
    import signal
    import subprocess
    import sys
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest, open_role

    def interrupt(root, point):
        result = subprocess.run(
            [sys.executable, str(Path(__file__).resolve()), '--interrupt-worker', str(root), point],
            capture_output=True, text=True, timeout=20)
        if result.returncode != -signal.SIGKILL or result.stdout.strip() != point:
            raise AssertionError(f'interruption missed {point}: {result.returncode}, {result.stdout!r}, {result.stderr!r}')

    def observation(db):
        return db.execute('SELECT observation FROM ci_owner_probe ORDER BY owner LIMIT 1').fetchone()[0]

    for mode in ('delete', 'wal'):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / 'split'
            enroll_index(root, assemble_index(index, root))
            delivery = load_manifest(root)
            for role in ('episodic', 'knowledge'):
                with closing(open_role(root, role)) as db:
                    if db.execute(f'PRAGMA journal_mode={mode}').fetchone() != (mode,):
                        raise AssertionError(f'could not set {mode}')
            interrupt(root, 'inside-source')
            with (closing(open_role(root, 'episodic')) as source, closing(open_role(root, 'knowledge')) as target):
                baseline = observation(source)
                if observation(target) != baseline or project_next(source, target, delivery) is not None:
                    raise AssertionError('interrupted source group leaked')
                group = write_reference_group(source, target, delivery, advance_first_owner)
            interrupt(root, 'before-target-commit')
            with closing(open_role(root, 'knowledge')) as target, transaction(target):
                if observation(target) != baseline or target_cursor(target, delivery) != (0, delivery.base):
                    raise AssertionError('interrupted destination transaction leaked')
            interrupt(root, 'after-target-commit')
            with (closing(open_role(root, 'episodic')) as source, closing(open_role(root, 'knowledge')) as target):
                with transaction(source):
                    if source_cursor(source, delivery) != (0, delivery.base):
                        raise AssertionError('interrupted destination delivery acknowledged too early')
                with transaction(target):
                    if observation(target) != baseline+1 or target_cursor(target, delivery) != (group.last, group.digest):
                        raise AssertionError('committed target group was lost')
                if not deliver_one(source, target, delivery) or deliver_one(source, target, delivery):
                    raise AssertionError('interrupted target receipt did not reconcile exactly once')
                if observation(target) != baseline+1:
                    raise AssertionError('restart replay applied the original mutation again')
    print('Prepared split recovers from process death at three commit boundaries in DELETE and WAL modes.')


def exercise_restore(index):
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest, open_role
    from r2_cognitive_split_restore_experiment import checkpoint_split, restore_split

    def expect_refusal(operation, reason):
        try:
            operation()
        except ValueError as error:
            if reason not in str(error):
                raise
        else:
            raise AssertionError(f'expected checkpoint refusal: {reason}')

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        live, snapshot, restored = (root / name for name in ('live', 'snapshot', 'restored'))
        delivery = enroll_index(live, assemble_index(index, live))
        with (closing(open_role(live, 'episodic')) as source, closing(open_role(live, 'knowledge')) as target):
            for db in (source, target):
                if db.execute('PRAGMA journal_mode=WAL').fetchone() != ('wal',):
                    raise AssertionError('expected a WAL checkpoint source')
            group = write_reference_group(source, target, delivery, advance_first_owner)
            expect_refusal(lambda: checkpoint_split(live, snapshot), 'unacknowledged')
            if not deliver_one(source, target, delivery):
                raise AssertionError('expected source group acknowledged before checkpoint')
            cut = checkpoint_split(live, snapshot)
            if cut != (group.last, group.digest):
                raise AssertionError('checkpoint missed acknowledged WAL group')
            write_reference_group(source, target, delivery, advance_first_owner)
            if not deliver_one(source, target, delivery):
                raise AssertionError('expected the live split to move past checkpoint')
        expect_refusal(lambda: restore_split(snapshot, restored, (0, delivery.base)), 'receipt or file images')
        if restore_split(snapshot, restored, cut) != delivery or load_manifest(restored) != delivery:
            raise AssertionError('restored split role identity changed')
        with (closing(open_role(restored, 'episodic')) as source, closing(open_role(restored, 'knowledge')) as target):
            if project_next(source, target, delivery) is not None:
                raise AssertionError('restored pair contained unacknowledged work')
            with transaction(source):
                if source_cursor(source, delivery) != cut:
                    raise AssertionError('restored pair did not retain exact acknowledged group')
        with (snapshot / 'knowledge.db').open('ab') as file:
            file.write(b'tampered')
        expect_refusal(lambda: restore_split(snapshot, root / 'damaged', cut), 'receipt or file images')
    print('Prepared split restores an exact WAL checkpoint and rejects the wrong cut and altered files.')


def exercise_formation_queue(index, extension, original_queue):
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, load_manifest, open_role

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        split, queue_path = root / 'split', root / 'queue.db'
        enroll_index(split, assemble_index(index, split))
        delivery = load_manifest(split)
        with (closing(sqlite3.connect(original_queue.resolve().as_uri()+'?mode=ro', uri=True)) as prepared,
              closing(open_db(queue_path)) as queue, closing(open_role(split, 'knowledge')) as target,
              closing(open_role(split, 'episodic')) as source):
            prepared.backup(queue)
            load_fixture_extension(queue, extension)
            load_fixture_extension(target, extension)
            generation, prior, turn = target.execute(
                'SELECT generation,min(native_id),max(native_id) FROM ci_ref WHERE owner=2 GROUP BY generation'
                ' HAVING count(*)>2 LIMIT 1').fetchone()
            with transaction(queue, True):
                offer, = queue.execute('SELECT r2_fixture_queue_admit(?,?,?)', (generation, prior, turn)).fetchone()
            args = delivery.binding.queue, delivery.binding.target, generation, offer, prior, turn

            def disposition():
                return queue.execute('SELECT state,candidate FROM ci_formation_offer WHERE id=?', (offer,)).fetchone()

            def acknowledge(db, path=queue_path, identity=args):
                def ack(connection):
                    return connection.execute('SELECT r2_fixture_queue_ack(?,?,?,?,?,?,?)',
                                              (str(path), *identity)).fetchone()[0]


                db.execute('PRAGMA query_only=ON')
                try:
                    return read_current(source, db, delivery, ack)
                finally:
                    db.execute('PRAGMA query_only=OFF')

            if acknowledge(target) is not None or disposition() != (1, None):
                raise AssertionError('pending queue offer acknowledged without a committed result')
            proposed = write_current(source, target, delivery, lambda db: db.execute(
                'SELECT r2_fixture_formation_publish(?,?,?,?,?,?,1)', args).fetchone()[0])
            if proposed<=0 or disposition() != (1, None):
                raise AssertionError('knowledge publication did not leave the independent queue pending')

            queue.execute("""CREATE TRIGGER test_block_queue BEFORE UPDATE ON ci_formation_offer
                             BEGIN SELECT RAISE(ABORT,'test interruption'); END""")
            try:
                acknowledge(target)
            except sqlite3.OperationalError as error:
                if 'projected formation acknowledgement failed' not in str(error):
                    raise
            else:
                raise AssertionError('failed queue acknowledgement was reported as committed')
            if disposition() != (1, None):
                raise AssertionError('failed queue acknowledgement changed the offer')
            queue.execute('DROP TRIGGER test_block_queue')

            wrong_path = root / 'foreign-queue.db'
            with closing(open_db(wrong_path)) as wrong_queue:
                queue.backup(wrong_queue)
                wrong_queue.execute('UPDATE ci_queue_meta SET token=?', (b'Q'*16,))
                try:
                    acknowledge(target, wrong_path)
                except sqlite3.OperationalError as error:
                    if 'projected formation acknowledgement failed' not in str(error):
                        raise
                else:
                    raise AssertionError('ack accepted a foreign queue with the same numeric offer ID')
                if wrong_queue.execute('SELECT state FROM ci_formation_offer WHERE id=?', (offer,)).fetchone() != (1,):
                    raise AssertionError('foreign queue changed on rejected acknowledgement')

            with closing(open_role(split, 'knowledge')) as reopened:
                load_fixture_extension(reopened, extension)
                if (acknowledge(reopened) != proposed or acknowledge(reopened) != proposed or
                        disposition() != (2, proposed)):
                    raise AssertionError('native queue did not recover the original committed formation receipt')
            if target.execute('SELECT count(*) FROM ci_formation_result WHERE queue=? AND offer=?',
                              (delivery.binding.queue, offer)).fetchone() != (1,):
                raise AssertionError('queue replay changed the number of committed formation receipts')
            with transaction(queue, True):
                empty, = queue.execute('SELECT r2_fixture_queue_admit(?,?,?)', (generation, prior, turn-1)).fetchone()
            empty_args = delivery.binding.queue, delivery.binding.target, generation, empty, prior, turn-1
            if (write_current(source, target, delivery, lambda db: db.execute(
                    'SELECT r2_fixture_formation_publish(?,?,?,?,?,?,0)', empty_args).fetchone()[0]) != 0 or
                    acknowledge(target, queue_path, empty_args) != 0 or queue.execute(
                    'SELECT state,candidate FROM ci_formation_offer WHERE id=?', (empty,)).fetchone() != (2, None)):
                raise AssertionError('a deliberate no-proposal outcome did not acknowledge exactly')
    print('Prepared queue replays an independently committed native formation after acknowledgement failure.')


def exercise_source_observation(index, extension, native):
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role

    with tempfile.TemporaryDirectory() as directory:
        split=Path(directory)/'split'
        delivery=enroll_index(split,assemble_index(index,split))
        with (closing(open_role(split,'episodic')) as source, closing(open_role(split,'knowledge')) as target):
            load_fixture_extension(source,extension)
            key=source.execute('SELECT generation,owner,native_id FROM ci_ref WHERE owner=2 ORDER BY id LIMIT 1').fetchone()

            def prepare(db):
                return db.execute('SELECT r2_fixture_observe_source(?,?,?,?)',(str(native),*key)).fetchone()[0]

            def apply(db):
                return db.execute('SELECT r2_fixture_observe_source()').fetchone()[0]

            def observation(db):
                return db.execute('SELECT observation,digest FROM ci_source_revision WHERE generation=? AND owner=? '
                                  'AND native_id=?',key).fetchone()

            def owner_observation(db):
                return db.execute('SELECT observation FROM ci_owner_probe WHERE owner=?',(key[1],)).fetchone()[0]

            expected=prepare(source)
            try:
                write_reference_group(source,target,delivery,prepare)
            except sqlite3.OperationalError as error:
                if 'native observation preparation failed' not in str(error):
                    raise
            else:
                raise AssertionError('native preparation was permitted inside a fenced write transaction')
            if prepare(source)!=expected:
                raise AssertionError('uncommitted attempt changed original observation')

            # Retain the same observation counter while changing its exact
            # contents. This models a discontinuous restored receipt rather
            # than an ordinary incrementing publication.
            old_observation,old_digest=observation(source)
            changed_digest=bytes([old_digest[0]^1])+old_digest[1:]
            write_reference_group(source,target,delivery,lambda db: db.execute(
                'UPDATE ci_source_revision SET digest=? WHERE generation=? AND owner=? AND native_id=?',
                (changed_digest,*key)))
            if not deliver_one(source,target,delivery):
                raise AssertionError('expected the intervening revision group')
            old_owner=owner_observation(source)
            try:
                write_reference_group(source,target,delivery,apply)
            except sqlite3.OperationalError as error:
                if 'prepared observation changed' not in str(error):
                    raise
            else:
                raise AssertionError('stale plan overwrote a changed exact receipt')
            if owner_observation(source)!=old_owner or observation(source)!=(old_observation,changed_digest):
                raise AssertionError('failed mixed publication leaked part of its source group')

            wanted=prepare(source)
            group=write_reference_group(source,target,delivery,apply)
            if (tuple(event.entity for event in group.events)!=('ci_owner_probe','ci_source_revision') or
                    not deliver_one(source,target,delivery) or
                    observation(source)!=observation(target) or observation(target)!=(wanted,old_digest) or
                    owner_observation(source)!=old_owner+1 or owner_observation(target)!=old_owner+1):
                raise AssertionError('native prepared observation did not publish and project both receipts')
    print('Native owner preparation stays outside locks and rejects a changed exact source receipt.')


def exercise_review_cut(index, extension):
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role

    with tempfile.TemporaryDirectory() as directory:
        split = Path(directory)/'split'
        delivery = enroll_index(split, assemble_index(index, split))
        with (closing(open_role(split, 'episodic')) as source, closing(open_role(split, 'knowledge')) as target,
              closing(open_db(Path(directory)/'original-index.db')) as baseline,
              closing(sqlite3.connect(index.resolve().as_uri()+'?mode=ro', uri=True)) as seed):
            seed.backup(baseline)
            for db in (baseline, source, target):
                load_fixture_extension(db, extension)
            tokens=delivery.binding.target,delivery.binding.journal
            with transaction(baseline):
                old=baseline.execute('SELECT r2_fixture_review_digest(1)').fetchone()[0]

            def projected(db):
                return db.execute('SELECT r2_fixture_review_digest(1,?,?)',tokens).fetchone()[0]

            def sample():
                target.execute('PRAGMA query_only=ON')
                try:
                    return read_current(source,target,delivery,projected)
                finally:
                    target.execute('PRAGMA query_only=OFF')

            if sample()!=old:
                raise AssertionError('concept review digest differed across equivalent prepared layouts')

            def observe(db):
                db.execute('UPDATE ci_source_revision SET observation=observation+1 '
                           'WHERE owner=2 AND native_id=1')

            write_reference_group(source,target,delivery,observe)
            if not deliver_one(source,target,delivery) or sample()!=old:
                raise AssertionError('same-content reread changed the prepared review fingerprint')
            key=source.execute('SELECT generation,owner,native_id FROM ci_ref WHERE id=1').fetchone()
            def revise(db):
                db.execute('SELECT r2_fixture_revision_observe(?,?,?)',key).fetchone()

            with transaction(baseline,True):
                observe(baseline)
                revise(baseline)
            write_reference_group(source,target,delivery,revise)
            if not deliver_one(source,target,delivery):
                raise AssertionError('expected a projected review revision')
            with transaction(baseline):
                changed=baseline.execute('SELECT r2_fixture_review_digest(1)').fetchone()[0]
            if changed==old or sample()!=changed:
                raise AssertionError('projected review did not preserve changed-source fingerprint')
    print('Prepared original and split concept reviews match before and after a native revision.')


def exercise_reasoning_delivery(index, extension, original_work):
    from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        split, work_path = root/'split', root/'workspace.db'
        delivery = enroll_index(split, assemble_index(index, split))
        with (closing(sqlite3.connect(original_work.resolve().as_uri()+'?mode=ro',uri=True)) as prepared,
              closing(open_db(work_path)) as work, closing(open_role(split,'episodic')) as source,
              closing(open_role(split,'knowledge')) as target):
            prepared.backup(work)
            load_fixture_extension(source,extension)
            load_fixture_extension(target,extension)
            tokens = delivery.binding.target, delivery.binding.journal
            base = 'SELECT generation,native_id,observation,revision,digest FROM ci_source_revision WHERE owner=2 AND native_id IN (3,4) ORDER BY native_id'

            def read(callback):
                target.execute('PRAGMA query_only=ON')
                try:
                    return read_current(source,target,delivery,callback)
                finally:
                    target.execute('PRAGMA query_only=OFF')

            def stage():
                def review(db):
                    digest, = db.execute('SELECT r2_fixture_review_digest(1,?,?)',tokens).fetchone()
                    return digest, list(db.execute(base))

                digest, observations = read(review)
                if len(observations)!=2:
                    raise AssertionError('expected two prepared reasoning sources')
                thread,version = work.execute(
                    'SELECT thread,max(version)+1 FROM ci_concept_checkpoint GROUP BY thread ORDER BY thread LIMIT 1').fetchone()
                with transaction(work,True):
                    work.execute('INSERT INTO ci_concept_checkpoint VALUES(?,?,1,?,?,1,?)',
                                 (thread,version,*tokens,digest))
                    receipt = work.execute(
                        'INSERT INTO ci_concept_reasoning(thread,version,wait,note,polarity,generation,native_id,'
                        'observation,revision,digest,quote_offset,quote_length,status) '
                        "VALUES(?,?,0,'fixture retained classification',-1,?,?,?,?,?,0,7,1)",
                        (thread,version,*observations[0])).lastrowid
                    work.executemany('INSERT INTO ci_concept_reasoning_source VALUES(?,?,?,?,?,?,?)',
                                     [(receipt, slot, *value) for slot,value in enumerate(observations,1)])
                return receipt, observations[1]

            def delivery_step(db, receipt, ack):
                return db.execute('SELECT r2_fixture_reasoning_delivery(?,?,?,?,?,?)',
                                  (str(work_path),receipt,ack,delivery.binding.workspace,*tokens)).fetchone()[0]

            def classification_count():
                return target.execute('SELECT count(*) FROM ci_candidate_evidence WHERE candidate=1 AND polarity=-1').fetchone()[0]

            old, other=stage()
            before=classification_count()
            write_reference_group(source,target,delivery,lambda db: db.execute(
                'SELECT r2_fixture_revision_observe(?,2,?)',other[:2]).fetchone())
            if (not deliver_one(source,target,delivery) or
                    write_current(source,target,delivery,lambda db: delivery_step(db,old,0))!=3 or
                    classification_count()!=before):
                raise AssertionError('a changed unclassified reasoning input did not invalidate the retained result')

            pending,_=stage()
            state=lambda: work.execute('SELECT status FROM ci_concept_reasoning WHERE id=?',(pending,)).fetchone()[0]
            if read(lambda db: delivery_step(db,pending,1))!=0 or state()!=1:
                raise AssertionError('workspace acknowledged before the exact classification was committed')
            if write_current(source,target,delivery,lambda db: delivery_step(db,pending,0))!=2 or state()!=1:
                raise AssertionError('classification did not publish distinctly from workspace acknowledgement')
            work.execute("""CREATE TRIGGER test_block_reasoning_ack BEFORE UPDATE ON ci_concept_reasoning
                         BEGIN SELECT RAISE(ABORT,'test interruption'); END""")
            try:
                read(lambda db: delivery_step(db,pending,1))
            except sqlite3.OperationalError as error:
                if 'projected reasoning delivery failed' not in str(error):
                    raise
            else:
                raise AssertionError('workspace ACK failure was hidden')
            work.execute('DROP TRIGGER test_block_reasoning_ack')
            if (state()!=1 or write_current(source,target,delivery,lambda db: delivery_step(db,pending,0))!=2 or
                    read(lambda db: delivery_step(db,pending,1))!=1 or
                    read(lambda db: delivery_step(db,pending,1))!=1 or state()!=2 or classification_count()!=before+1):
                raise AssertionError('reasoning receipt did not replay exactly after the workspace ACK failure')
    print('Prepared projected reasoning rejects a changed basis and replays an exact workspace acknowledgement.')


if __name__ == '__main__':
    import sys

    if len(sys.argv) == 4 and sys.argv[1] == '--interrupt-worker':
        interrupt_worker(Path(sys.argv[2]), sys.argv[3])
    elif '--prepared-index' in sys.argv:
        parser = ArgumentParser(description=__doc__)
        parser.add_argument('--prepared-index', type=Path, required=True)
        parser.add_argument('--reference-extension', type=Path)
        parser.add_argument('--prepared-queue', type=Path)
        parser.add_argument('--prepared-native', type=Path)
        parser.add_argument('--prepared-workspace', type=Path)
        args = parser.parse_args()
        index = args.prepared_index
        exercise_prepared_index(index)
        exercise_split_binding(index)
        exercise_knowledge_writer(index)
        exercise_interruption(index)
        exercise_restore(index)
        if args.reference_extension is not None:
            exercise_native_reference(index, args.reference_extension)
            exercise_review_cut(index,args.reference_extension)
        if args.prepared_queue is not None:
            if args.reference_extension is None:
                parser.error('--prepared-queue needs --reference-extension')
            exercise_formation_queue(index, args.reference_extension, args.prepared_queue)
        if args.prepared_native is not None:
            if args.reference_extension is None:
                parser.error('--prepared-native needs --reference-extension')
            exercise_source_observation(index,args.reference_extension,args.prepared_native)
        if args.prepared_workspace is not None:
            if args.reference_extension is None:
                parser.error('--prepared-workspace needs --reference-extension')
            exercise_reasoning_delivery(index,args.reference_extension,args.prepared_workspace)
    else:
        unittest.main()
