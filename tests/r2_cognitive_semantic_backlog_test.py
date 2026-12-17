"""Detached observation tests; no original-host or model execution."""
from contextlib import closing
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
import sqlite3
import unittest

from r2_cognitive_semantic_backlog import (index_snapshot, workspace_snapshot,
    snapshot, report, valid_report, epoch_delta)

G, OTHER, A, B = b"g"*16, b"h"*16, b"a"*32, b"b"*32

INDEX_SCHEMA = """
CREATE TABLE ci_history_epoch(id,serial);
INSERT INTO ci_history_epoch VALUES(1,10);
CREATE TABLE ci_history_epoch_barrier(id,serial);
INSERT INTO ci_history_epoch_barrier VALUES(1,3);
CREATE TABLE ci_history_candidate_epoch(candidate,serial);
CREATE TABLE ci_inventory_extra_epoch(candidate,serial);
CREATE TABLE ci_inventory_membership_epoch(candidate,serial);
CREATE TABLE ci_cue_reconcile_state(singleton,boot_queue,boot_offer,boot_done,candidate_after,candidate_through);
INSERT INTO ci_cue_reconcile_state VALUES(1,zeroblob(16),0,1,0,0);
CREATE TABLE ci_formation_result(queue,offer);
CREATE TABLE ci_cue_event(id,queue,offer,generation,prior_id,turn_id);
CREATE TABLE ci_cue_reconcile_candidate(candidate,after_event);
CREATE TABLE ci_candidate(id,subject,object,predicate,scope);
CREATE TABLE ci_ref(id,generation,owner,native_id);
CREATE TABLE ci_candidate_evidence(id,candidate);
CREATE TABLE ci_candidate_cue(id,candidate);
CREATE TABLE ci_inventory_pass(candidate,epoch,classification_through,cue_through,classification_after,cue_after,
    classified,cues,sources,roots,complete,digest);
CREATE TABLE ci_inventory_native_pass(candidate,pass,membership,catalog_epoch,classification_through,cue_through,
    total,visited,resolved,admissible,checked_epoch,checked,current,current_text,phase,catalog_digest);
"""
WORK_SCHEMA = """
CREATE TABLE ci_thread(id,version,state);
CREATE TABLE ci_concept_checkpoint(thread,version,candidate,digest);
CREATE TABLE ci_extended_retry_v1(thread,review,basis_fence,version,receipt);
CREATE TABLE ci_extended_session(thread,start_version,candidate,epoch,total,review,inventory);
CREATE TABLE ci_extended_gap(thread,review,fence,version);
CREATE TABLE ci_extended_deferred_v1(thread,review,fence,version);
CREATE TABLE ci_extended_assessment(thread,start_version,version);
CREATE TABLE ci_extended_synthesis(thread,start_version,version,through_count);
"""


def sample_fixture(stage):
    return {"stage":stage,"observation_elapsed_ms":0,
            "index":{"global_serial":1,"shared_barrier":1,"bootstrap_queue":"0"*32,
                     "bootstrap_offer":0,"bootstrap_done":True,"bootstrap_missing_events":0,
                     "visit_after":0,"visit_through":0,"cue_event_head":0,"candidates":{}},
            "threads":{}}


def empty_report(layout, restart=False):
    labels = ("initial","restart","final") if restart else ("initial","final")
    return report(layout,[sample_fixture(stage) for stage in labels])


def fill_index(db):
    db.executescript(INDEX_SCHEMA)
    db.executemany("INSERT INTO ci_ref VALUES(?,?,?,?)",
                   [(1,G,2,100),(2,G,2,101),(3,G,2,200),(4,G,2,201),(5,OTHER,2,100)])
    db.executemany("INSERT INTO ci_candidate VALUES(?,?,?,?,?)",
                   [(1,1,2,"likes","scope"),(2,3,4,"likes","scope"),(3,1,1,"legacy","scope")])
    db.execute("INSERT INTO ci_history_candidate_epoch VALUES(1,6)")
    db.execute("INSERT INTO ci_inventory_extra_epoch VALUES(1,9)")
    db.execute("INSERT INTO ci_inventory_membership_epoch VALUES(1,7)")
    db.execute("INSERT INTO ci_cue_reconcile_candidate VALUES(1,10)")
    events = [(10,G,100,140),(30,G,100,101),(100,G,100,150),(500,G,101,180),
              (900,OTHER,100,150),(1000,G,999,1001)]
    db.executemany("INSERT INTO ci_cue_event VALUES(?,?,?,?,?,?)",
                   [(eid,G,n,gen,prior,turn) for n,(eid,gen,prior,turn) in enumerate(events,1)])
    db.executemany("INSERT INTO ci_formation_result VALUES(?,?)",[(G,n) for n in range(1,8)])
    db.executemany("INSERT INTO ci_candidate_evidence VALUES(?,1)",[(n*100,) for n in range(1,36)])
    db.executemany("INSERT INTO ci_candidate_cue VALUES(?,1)",[(20,),(90,)])
    db.execute("INSERT INTO ci_inventory_pass VALUES(1,9,3500,90,1000,0,10,0,5,4,0,?)",(A,))
    db.execute("INSERT INTO ci_inventory_native_pass VALUES(1,1,7,9,3500,90,5,3,2,1,0,0,0,0,1,?)",(A,))


def fill_work(db):
    db.executescript(WORK_SCHEMA)
    db.execute("INSERT INTO ci_thread VALUES(1,5,2)")
    db.executemany("INSERT INTO ci_concept_checkpoint VALUES(1,?,1,?)",[(1,A),(2,A),(5,A)])
    db.execute("INSERT INTO ci_extended_session VALUES(1,2,1,9,5,?,?)",(A,A))
    db.execute("INSERT INTO ci_extended_assessment VALUES(1,2,2)")
    db.execute("INSERT INTO ci_extended_gap VALUES(1,?,0,3)",(A,))
    db.execute("INSERT INTO ci_extended_deferred_v1 VALUES(1,?,0,5)",(A,))


class SemanticBacklogTests(unittest.TestCase):
    def test_candidate_local_epochs_exact_sparse_backlog_and_reflexive_union(self):
        with closing(sqlite3.connect(":memory:")) as db:
            fill_index(db)
            initial = index_snapshot(db)
            one,two,three = (initial["candidates"][str(i)] for i in (1,2,3))
            self.assertEqual((one["effective_epoch"],one["effective_membership_epoch"]),(9,7))
            self.assertEqual((two["effective_epoch"],two["effective_membership_epoch"]),(3,3))
            self.assertEqual(one["pending_materialized_events"],2)
            self.assertEqual(two["pending_materialized_events"],0)
            self.assertEqual(three["pending_materialized_events"],3)
            self.assertEqual(initial["bootstrap_missing_events"],1)
            self.assertEqual(one["catalog"]["unvisited_classification_rows"],25)
            self.assertEqual(one["catalog"]["unvisited_cue_rows"],2)
            self.assertFalse(one["catalog"]["observed_boundary_matches"])
            self.assertEqual(one["native_pass"]["unvisited"],2)
            self.assertEqual(one["native_pass"]["observed_unresolved"],1)
            db.execute("UPDATE ci_history_epoch SET serial=12")
            middle = index_snapshot(db)
            changes = epoch_delta({"index":initial},{"index":middle})
            self.assertEqual(changes["global_serial_delta"],2)
            self.assertEqual(changes["effective_epoch_changed_candidates"],0)
            db.execute("UPDATE ci_inventory_extra_epoch SET serial=12 WHERE candidate=1")
            db.execute("UPDATE ci_history_epoch_barrier SET serial=11")
            final = index_snapshot(db)
            changes = epoch_delta({"index":middle},{"index":final})
            self.assertEqual(changes["inventory_stamp_changed_candidates"],1)
            self.assertEqual(changes["effective_epoch_changed_candidates"],3)
            self.assertEqual(changes["shared_barrier_delta"],8)

    def test_retry_and_intervening_basis_do_not_resurrect_old_dispositions(self):
        with closing(sqlite3.connect(":memory:")) as db:
            fill_work(db)
            p = workspace_snapshot(db)["1"]["persisted_pass"]
            self.assertEqual((p["total"],p["assessed"],p["gaps"],p["deferred"],p["unvisited"],p["unassessed"]),
                             (5,1,1,1,2,4))
            db.execute("UPDATE ci_thread SET version=7")
            db.executemany("INSERT INTO ci_concept_checkpoint VALUES(1,?,1,?)",[(6,A),(7,A)])
            db.execute("INSERT INTO ci_extended_retry_v1 VALUES(1,?,0,6,20)",(A,))
            db.execute("INSERT INTO ci_extended_session VALUES(1,7,1,9,5,?,?)",(A,A))
            db.execute("INSERT INTO ci_extended_assessment VALUES(1,7,7)")
            p = workspace_snapshot(db)["1"]["persisted_pass"]
            self.assertEqual((p["review_pass"],p["assessed"],p["gaps"],p["deferred"],p["unvisited"]),(2,1,0,0,4))
            db.execute("UPDATE ci_thread SET version=9")
            db.executemany("INSERT INTO ci_concept_checkpoint VALUES(1,?,1,?)",[(8,B),(9,A)])
            p = workspace_snapshot(db)["1"]["persisted_pass"]
            self.assertEqual((p["basis_fence"],p["review_pass"],p["total"],p["unvisited"],p["assessed"]),(8,1,None,None,0))

    def test_stopped_layout_routes_and_readonly_snapshots(self):
        for layout, physical in (
            ("one-file",{"combined":"roles.db"}),
            ("three-file",{"workspace":"work.db","index":"index.db"}),
            ("four-file",{"workspace":"work.db","knowledge":"knowledge.db","episodic":"decoy.db"})):
            with self.subTest(layout=layout), TemporaryDirectory() as directory:
                root = Path(directory)
                work = root/physical.get("workspace",physical.get("combined"))
                index = root/physical.get("knowledge",physical.get("index",physical.get("combined")))
                with closing(sqlite3.connect(index)) as db, db:
                    fill_index(db)
                with closing(sqlite3.connect(work)) as db, db:
                    fill_work(db)
                before = {p.name:p.read_bytes() for p in root.iterdir()}
                initial = snapshot(root,layout,physical,"initial")
                final = snapshot(root,layout,physical,"final")
                receipt = report(layout,[initial,final])
                self.assertTrue(valid_report(receipt,layout,False))
                self.assertEqual(receipt["final"]["candidates"],3)
                self.assertEqual(receipt["final"]["stored_semantic_unvisited"],2)
                self.assertEqual(receipt["final"]["reconciliation_pending_materialized_events"],5)
                self.assertEqual(before,{p.name:p.read_bytes() for p in root.iterdir()})
                for mutate in (lambda r:r["samples"][-1]["index"]["candidates"]["1"].update(effective_epoch=99),
                               lambda r:r["samples"][-1]["threads"]["1"]["persisted_pass"].update(unvisited=0),
                               lambda r:r["final"].update(candidates=0),
                               lambda r:r["epoch_total"].update(global_serial_delta=9)):
                    bad=deepcopy(receipt)
                    mutate(bad)
                    self.assertFalse(valid_report(bad,layout,False))
                self.assertFalse(valid_report(receipt,layout,True))


if __name__ == "__main__":
    unittest.main()
