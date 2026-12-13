"""Synthetic file-backed regression for V40's read-only progress observer."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import threading
import unittest
from unittest.mock import patch
import r2_cognitive_workload_progress as observer
from r2_cognitive_workload_progress import progress
from r2_cognitive_drain_observation import observe_live_drain

G, Q, T, D, E = b'g'*16, b'q'*16, b't'*16, b'd'*32, b'e'*32


class ProgressTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.workspace = Path(tmp.name)
        (self.workspace / 'R2').mkdir()
        self.native = self.workspace / 'R2' / 'r2_memory.db'
        self.queue = self.workspace / 'cognitive-queue.db'
        self.index = self.workspace / 'cognitive-index.db'
        self.schema(self.native, 'CREATE TABLE r2_ci_store_identity(id,generation);')
        self.schema(self.queue, '''CREATE TABLE ci_queue_meta(id,token,target);
            CREATE TABLE ci_job(generation,owner,method,native_id,revision,digest,episode,state,observation);''')
        self.schema(self.index, '''CREATE TABLE ci_consolidation_meta(id,token);
            CREATE TABLE ci_turn_receipt(generation,owner,method,native_id,revision,digest,episode);
            CREATE TABLE ci_episode(id,kind,anchor_ref);
            CREATE TABLE ci_ref(id,generation,owner,native_id);
            CREATE TABLE ci_member(episode_id,ref_id,role);
            CREATE TABLE ci_source_revision(generation,owner,native_id,observation,revision,status,known,format,digest);
            CREATE TABLE ci_turn_feed(queue,scan_id);
            CREATE TABLE ci_turn_scan(id,generation,after_id,through_id);''')
        self.sql(self.native,'INSERT INTO r2_ci_store_identity VALUES(1,?)',G)
        self.sql(self.queue,'INSERT INTO ci_queue_meta VALUES(1,?,?)',Q,T)
        self.sql(self.index,'INSERT INTO ci_consolidation_meta VALUES(1,?)',T)
        self.sql(self.index,'INSERT INTO ci_turn_scan VALUES(1,?,2,100)',G)
        self.sql(self.index,'INSERT INTO ci_turn_feed VALUES(?,1)',Q)
        self.cohorts = {'historical':{1},'appended':{2},'foreground':{3}}

    @staticmethod
    def schema(path, sql):
        with closing(sqlite3.connect(path)) as db, db: db.executescript(sql)

    @staticmethod
    def sql(path, sql, *args):
        with closing(sqlite3.connect(path)) as db, db: db.execute(sql,args)

    def observe(self, name='historical'):
        return progress(self.workspace,self.cohorts)['cohorts'][name]

    def revision(self, event=1, revision=1, digest=D, obs=2):
        self.sql(self.index,'INSERT INTO ci_source_revision VALUES(?,2,?,?,?,1,1,1,?)',G,event,obs,revision,digest)

    def job(self,event=1,revision=1,digest=D,episode=10,state=5,obs=1):
        self.sql(self.queue,'INSERT INTO ci_job VALUES(?,2,1,?,?,?,?,?,?)',G,event,revision,digest,episode,state,obs)

    def receipt(self,event=1,revision=1,digest=D,episode=10):
        self.sql(self.index,'INSERT INTO ci_episode VALUES(?,\'conversation_turn\',?)',episode,episode+100)
        self.sql(self.index,'INSERT INTO ci_ref VALUES(?,?,2,?)',episode+100,G,event)
        self.sql(self.index,'INSERT INTO ci_member VALUES(?,?,1)',episode,episode+100)
        self.sql(self.index,'INSERT INTO ci_turn_receipt VALUES(?,2,1,?,?,?,?)',G,event,revision,digest,episode)

    def complete(self):
        self.revision(); self.receipt(); self.job()

    def test_empty(self):
        self.assertEqual(self.observe()['remaining'],1)
        self.assertEqual(progress(self.workspace,self.cohorts)['feed'],(2,100))

    def test_admission_publication_acknowledgment(self):
        self.revision(); self.job(episode=None,state=1)
        result = self.observe()
        self.assertEqual((result['admitted'],result['published'],result['acknowledged']),(1,0,0))
        self.receipt()
        result = self.observe()
        self.assertEqual((result['admitted'],result['published'],result['acknowledged']),(1,1,0))
        self.sql(self.queue,'UPDATE ci_job SET episode=10,state=5')
        result = self.observe()
        self.assertEqual((result['admitted'],result['published'],result['acknowledged'],result['remaining']),(1,1,1,0))

    def test_changed_revision_needs_new_delivery(self):
        self.complete()
        self.sql(self.index,'UPDATE ci_source_revision SET observation=3,revision=2,digest=?',E)
        result = self.observe()
        self.assertEqual((result['acknowledged'],result['remaining'],result['historical_only']),(0,1,1))
        self.job(revision=2,digest=E,episode=None,state=1,obs=3)
        self.assertEqual(self.observe()['admitted'],1)
        self.receipt(revision=2,digest=E,episode=11)
        self.assertEqual(self.observe()['remaining'],1)
        self.sql(self.queue,'UPDATE ci_job SET episode=11,state=5 WHERE revision=2')
        result = self.observe()
        self.assertEqual((result['acknowledged'],result['remaining'],result['historical_only']),(1,0,0))

    def test_temporary_outage_or_missing(self):
        self.complete()
        self.sql(self.index,'UPDATE ci_source_revision SET status=5')
        result = self.observe()
        self.assertEqual((result['observed_current'],result['historical_acknowledged'],result['remaining']),(0,1,1))
        self.sql(self.index,'UPDATE ci_source_revision SET status=2,known=2,revision=2,observation=3,digest=NULL')
        self.assertEqual(self.observe()['historical_only'],1)
        self.sql(self.index,'DELETE FROM ci_source_revision')
        self.assertEqual(self.observe()['remaining'],1)

    def test_reobserved_identical_bytes(self):
        self.complete()
        self.sql(self.index,'UPDATE ci_source_revision SET observation=50')
        self.assertEqual(self.observe()['remaining'],0)
        self.sql(self.queue,'UPDATE ci_job SET observation=51')
        self.assertEqual(self.observe()['remaining'],1)

    def test_lost_or_malformed_destination(self):
        self.complete()
        for sql in ('DELETE FROM ci_turn_receipt','UPDATE ci_member SET role=2',
                    'UPDATE ci_ref SET native_id=99','UPDATE ci_ref SET owner=5',
                    'UPDATE ci_episode SET kind=\'other\'',
                    'INSERT INTO ci_turn_receipt SELECT * FROM ci_turn_receipt'):
            with self.subTest(sql=sql):
                with closing(sqlite3.connect(self.index)) as db:
                    # Commit injected damage so the independent observer sees it.
                    db.execute('BEGIN')
                    original = list(db.iterdump())
                    db.execute(sql);db.commit()
                    try:
                        with self.assertRaises(AssertionError): self.observe()
                    finally:
                        names = [row[0] for row in db.execute("SELECT name FROM sqlite_schema WHERE type='table'")]
                        for name in names: db.execute('DROP TABLE '+name)
                        db.commit();db.executescript('\n'.join(original))

    def test_mismatched_job_episode_and_target(self):
        self.complete()
        self.sql(self.queue,'UPDATE ci_job SET episode=11')
        with self.assertRaises(AssertionError): self.observe()
        self.sql(self.queue,'UPDATE ci_job SET episode=10')
        self.sql(self.index,'UPDATE ci_consolidation_meta SET token=?',Q)
        with self.assertRaises(AssertionError): self.observe()

    def test_cohorts_and_other_generation(self):
        self.complete()
        self.revision(event=2);self.receipt(event=2,episode=12);self.job(event=2,episode=12)
        self.sql(self.queue,'INSERT INTO ci_job VALUES(?,2,1,3,1,?,30,5,1)',Q,D)
        result = progress(self.workspace,self.cohorts)['cohorts']
        self.assertEqual([result[n]['remaining'] for n in self.cohorts],[0,0,1])
        self.assertEqual(result['foreground']['historical_admitted'],0)

    def test_queue_snapshot_precedes_concurrent_publication(self):
        self.revision(); self.job(episode=None,state=2)
        for path in (self.queue,self.index):
            with closing(sqlite3.connect(path)) as db:
                self.assertEqual(db.execute('PRAGMA journal_mode=WAL').fetchone(),('wal',))
        queue_sampled, published = threading.Event(), threading.Event()
        original_ro = observer.ro

        def wait_for_publication(path):
            if path == self.index:
                queue_sampled.set()
                if not published.wait(5): raise TimeoutError('publication barrier')
            return original_ro(path)

        def writer():
            if not queue_sampled.wait(5): raise TimeoutError('queue sampling barrier')
            try:
                self.receipt()
                self.sql(self.queue,'UPDATE ci_job SET episode=10,state=5')
            finally: published.set()

        with ThreadPoolExecutor(max_workers=1) as pool:
            future = pool.submit(writer)
            with patch.object(observer,'ro',side_effect=wait_for_publication):
                first = self.observe()
            future.result(timeout=5)
        self.assertEqual((first['published'],first['acknowledged'],first['remaining']),(1,0,1))
        self.assertEqual(self.observe()['remaining'],0)

    def test_large_immutable_cohorts(self):
        # Same default history and concurrent-append sizes as the V40
        # runner. This measures only the observer, not a native scheduler.
        counts = (4096,128,32)
        total = sum(counts)
        self.cohorts = {'historical':set(range(1,4097)),
                        'appended':set(range(4097,4225)),
                        'foreground':set(range(4225,total+1))}
        with closing(sqlite3.connect(self.queue)) as db, db:
            db.executemany('INSERT INTO ci_job VALUES(?,2,1,?,1,?,?,5,1)',
                           ((G,i,D,i) for i in range(1,total+1)))
        with closing(sqlite3.connect(self.index)) as db, db:
            db.executemany('INSERT INTO ci_episode VALUES(?,\'conversation_turn\',?)',
                           ((i,i) for i in range(1,total+1)))
            db.executemany('INSERT INTO ci_ref VALUES(?,?,2,?)',
                           ((i,G,i) for i in range(1,total+1)))
            db.executemany('INSERT INTO ci_member VALUES(?,?,1)',
                           ((i,i) for i in range(1,total+1)))
            db.executemany('INSERT INTO ci_turn_receipt VALUES(?,2,1,?,1,?,?)',
                           ((G,i,D,i) for i in range(1,total+1)))
            db.executemany('INSERT INTO ci_source_revision VALUES(?,2,?,1,1,1,1,1,?)',
                           ((G,i,D) for i in range(1,total+1)))
        result = progress(self.workspace,self.cohorts)['cohorts']
        self.assertEqual([c['acknowledged'] for c in result.values()],list(counts))
        self.assertEqual([c['remaining'] for c in result.values()],[0,0,0])
        self.sql(self.index,'UPDATE ci_source_revision SET observation=2,revision=2,digest=? WHERE native_id IN (1,4097,4225)',E)
        result = progress(self.workspace,self.cohorts)['cohorts']
        self.assertEqual([c['remaining'] for c in result.values()],[1,1,1])
        self.assertEqual([c['historical_only'] for c in result.values()],[1,1,1])

    def test_live_drain_uses_actual_sqlite_progress(self):
        self.revision(); self.job(episode=None,state=2)
        self.cohorts = {'history':{1}}
        calls, now = 0, 0.0
        def clock(): return now
        def sleep(seconds):
            nonlocal now
            now += seconds
        def collect():
            nonlocal calls, now
            calls += 1
            if calls == 2:
                self.receipt()
            if calls == 3:
                self.sql(self.queue,'UPDATE ci_job SET episode=10,state=5')
            result = progress(self.workspace,self.cohorts)
            now += .01
            return result, {'sqlite_bytes':sum(p.stat().st_size for p in (self.native,self.queue,self.index))}
        result = observe_live_drain(2,collect,lambda: True,clock=clock,sleep=sleep)
        self.assertEqual(result['samples'],3)
        self.assertTrue(result['complete_at_last_sample'])
        self.assertEqual(result['cohorts']['history']['positive_ack_delta'],1)
        self.assertAlmostEqual(result['cohorts']['history']['first_complete_ms'],530)
        self.assertGreater(result['resource_peaks']['sqlite_bytes'],0)

    def test_exact_traced_stages_do_not_reuse_old_revision(self):
        self.complete()
        result = progress(self.workspace,self.cohorts,trace_cohorts=('historical','foreground'))
        self.assertEqual(result['event_stages'][1],{'revision':1,'digest':D.hex(),
            'admitted':True,'published':True,'acknowledged':True})
        self.assertIsNone(result['event_stages'][3])
        self.assertNotIn('event_stages',progress(self.workspace,self.cohorts))
        self.sql(self.index,'UPDATE ci_source_revision SET observation=3,revision=2,digest=?',E)
        result = progress(self.workspace,self.cohorts,trace_cohorts=('historical',))
        self.assertEqual(result['event_stages'][1],{'revision':2,'digest':E.hex(),
            'admitted':False,'published':False,'acknowledged':False})
        self.sql(self.index,'UPDATE ci_source_revision SET status=5')
        self.assertIsNone(progress(self.workspace,self.cohorts,
            trace_cohorts=('historical',))['event_stages'][1])

    def test_no_mutation_and_malformed_registry(self):
        self.complete()
        files = (self.native,self.queue,self.index)
        before = [p.read_bytes() for p in files]
        self.observe()
        self.assertEqual(before,[p.read_bytes() for p in files])
        self.sql(self.index,'UPDATE ci_source_revision SET revision=3,observation=2')
        with self.assertRaises(AssertionError): self.observe()


if __name__ == '__main__': unittest.main()
