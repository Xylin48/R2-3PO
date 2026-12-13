"""Reduced SQLite fixture for the cross-revision classification observer."""
from contextlib import closing
import sqlite3
import unittest
from r2_cognitive_classification_history import classification_history, verify_classification_history

G, T, J, D, R = b'g'*16, b't'*16, b'j'*16, b'd'*32, b'r'*32


class HistoryTest(unittest.TestCase):
    def setUp(self):
        self.work = sqlite3.connect(':memory:')
        self.index = sqlite3.connect(':memory:')
        self.addCleanup(self.work.close)
        self.addCleanup(self.index.close)
        self.work.executescript('''
            CREATE TABLE ci_concept_reasoning(id,thread,version,wait,note,polarity,generation,native_id,observation,revision,digest,quote_offset,quote_length,status);
            CREATE TABLE ci_concept_checkpoint(thread,version,candidate,target,journal,digest);
            CREATE TABLE ci_concept_reasoning_source(receipt,slot,generation,native_id,observation,revision,digest);
            CREATE TABLE ci_concept_comparison_receipt(receipt,thread,version,candidate,cue,generation,native_id,slot,reason);
        ''')
        self.index.executescript('''
            CREATE TABLE ci_candidate_evidence(id,candidate,evidence,root,ev_rev,root_rev,ev_digest,root_digest,polarity,basis);
            CREATE TABLE ci_ref(id,generation,owner,native_id);
        ''')
        self.work.execute('INSERT INTO ci_concept_reasoning VALUES(1,2,3,1,\'Original interpretation\',-1,?,4,7,6,?,0,8,1)', (G,D))
        self.work.execute('INSERT INTO ci_concept_checkpoint VALUES(2,3,5,?,?,?)', (T,J,R))
        self.work.execute('INSERT INTO ci_concept_reasoning_source VALUES(1,1,?,4,7,6,?)', (G,D))
        self.work.execute('INSERT INTO ci_concept_comparison_receipt VALUES(1,2,3,5,8,?,4,1,0)', (G,))
        self.index.execute('INSERT INTO ci_ref VALUES(1,?,2,4)', (G,))
        self.work.commit(); self.index.commit()

    def observe(self):
        history = {}
        for db, owner in ((self.work,'workspace'),(self.index,'index')):
            with db:
                db.execute('BEGIN')
                history.update(classification_history(db,owner))
        verify_classification_history(history)
        return history

    def deliver(self):
        with self.index:
            self.index.execute('INSERT INTO ci_candidate_evidence VALUES(10,5,1,1,6,6,?,?,-1,1)', (D,D))
        with self.work:
            self.work.execute('UPDATE ci_concept_reasoning SET status=2')

    def test_pending_and_terminal(self):
        before = self.observe()
        self.assertFalse(before['classification_applied'])
        with self.index:
            self.index.execute('INSERT INTO ci_candidate_evidence VALUES(10,5,1,1,6,6,?,?,-1,1)', (D,D))
        middle = self.observe()
        self.assertFalse(middle['classification_terminal'])
        with self.work:
            self.work.execute('UPDATE ci_concept_reasoning SET status=2')
        after = self.observe()
        self.assertEqual(before['classification_decisions'], after['classification_decisions'])
        self.assertEqual(after['classification_applied'], after['classification_destinations'])
        self.assertEqual(after['classification_terminal'], {(1,2)})

    def test_applied_without_exact_destination(self):
        with self.work:
            self.work.execute('UPDATE ci_concept_reasoning SET status=2')
        with self.assertRaises(AssertionError): self.observe()
        with self.index:
            self.index.execute('INSERT INTO ci_candidate_evidence VALUES(10,5,1,1,5,5,?,?, -1,1)', (D,D))
        with self.assertRaises(AssertionError): self.observe()
        with self.index:
            self.index.execute('UPDATE ci_candidate_evidence SET ev_rev=6,root_rev=6,polarity=1')
        with self.assertRaises(AssertionError): self.observe()

    def test_immutable_grouped_premises(self):
        self.deliver()
        before = self.observe()
        with self.work:
            self.work.execute('INSERT INTO ci_concept_reasoning_source VALUES(1,2,?,9,1,1,?)',(G,D))
        after = self.observe()
        self.assertFalse(before['classification_decisions'] <= after['classification_decisions'])
        with self.work:
            self.work.execute('DELETE FROM ci_concept_reasoning_source WHERE slot=2')
            self.work.execute("UPDATE ci_concept_reasoning SET note='Changed interpretation'")
        self.assertFalse(before['classification_decisions'] <= self.observe()['classification_decisions'])
        with self.work:
            self.work.execute("UPDATE ci_concept_reasoning SET note='Original interpretation'")
            self.work.execute('UPDATE ci_concept_comparison_receipt SET cue=9')
        self.assertFalse(before['classification_decisions'] <= self.observe()['classification_decisions'])

    def test_invalid_workspace_rows(self):
        for sql in (
            'UPDATE ci_concept_reasoning SET observation=8',
            'UPDATE ci_concept_reasoning SET status=2.5',
            'UPDATE ci_concept_reasoning SET wait=1.5',
            'DELETE FROM ci_concept_checkpoint',
            'UPDATE ci_concept_reasoning_source SET slot=2',
            'UPDATE ci_concept_comparison_receipt SET candidate=6',
            'UPDATE ci_concept_comparison_receipt SET native_id=8',
            'UPDATE ci_concept_comparison_receipt SET reason=1',
        ):
            with self.subTest(sql=sql):
                self.work.execute('BEGIN')
                try:
                    self.work.execute(sql)
                    with self.assertRaises(AssertionError): classification_history(self.work,'workspace')
                finally: self.work.rollback()

    def test_legacy_without_optional_comparison(self):
        with self.work:
            self.work.execute('DROP TABLE ci_concept_comparison_receipt')
        before = self.observe()
        self.deliver()
        after = self.observe()
        self.assertEqual(before['classification_decisions'],after['classification_decisions'])

    def test_lineage_faults(self):
        self.deliver()
        for sql in (
            'UPDATE ci_candidate_evidence SET root_rev=7',
            'UPDATE ci_candidate_evidence SET ev_digest=zeroblob(31)',
            'UPDATE ci_candidate_evidence SET basis=2',
            'UPDATE ci_ref SET owner=5',
            'DELETE FROM ci_ref',
            'INSERT INTO ci_candidate_evidence SELECT 11,candidate,evidence,root,ev_rev,root_rev,ev_digest,root_digest,polarity,basis FROM ci_candidate_evidence',
        ):
            with self.subTest(sql=sql):
                self.index.execute('BEGIN')
                try:
                    self.index.execute(sql)
                    with self.assertRaises(AssertionError): classification_history(self.index,'index')
                finally: self.index.rollback()

    def test_mirror_not_direct(self):
        self.deliver()
        with self.index:
            self.index.execute('INSERT INTO ci_ref VALUES(2,?,5,4)',(G,))
            self.index.execute('INSERT INTO ci_candidate_evidence VALUES(11,5,2,1,2,6,?,?,1,2)',(R,D))
        history = self.observe()
        self.assertEqual(len(history['classification_lineages']),2)
        self.assertEqual(len(history['classification_destinations']),1)

    def test_empty_legacy(self):
        with closing(sqlite3.connect(':memory:')) as db, db:
            db.execute('BEGIN')
            self.assertEqual(classification_history(db,'workspace'),{})
            self.assertEqual(classification_history(db,'index'),{})


if __name__ == '__main__': unittest.main()
