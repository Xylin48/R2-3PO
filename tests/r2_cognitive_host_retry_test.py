"""Scoped SQLite/transport receipt tests for explicit deferred review.

These synthesize ledger rows to test the verifier, not native host acceptance.
"""
import json
import sqlite3
import unittest
from contextlib import closing

from r2_cognitive_host_review import (ROOTS, PAGES, ASSESS, SYNTH, ADOPT,
    DEFER, RETRY, DEFER_ORDINAL, review_choice, verify_review,
    deferred_restart_choice, deferred_restart_snapshot, verify_deferred_restart)
from r2_cognitive_host_review_test import BASE, CANDIDATE, THREAD, GEN, SEAL, request


def retry_request(visited, pass_number, prior=None):
    data = request(visited)
    stage = data["extended_semantic_review"]
    stage.update(review_pass=pass_number, retry_available=False)
    if pass_number == 1:
        stage["deferred_roots"] = int(visited >= DEFER_ORDINAL)
        stage["explicitly_assessed"] = visited-stage["deferred_roots"]
        if visited == ROOTS:
            stage["retry_available"] = True
            for key in ("integrated_rationales", "synthesis_complete", "previous_synthesis", "next_rationales"):
                stage.pop(key)
    elif visited < ROOTS:
        stage["prior_disposition"] = prior
    return data


def fixture(db):
    db.executescript("""
        CREATE TABLE ci_extended_assessment(thread,start_version,ordinal,native_id,revision,receipt,slot,generation,kind,note,digest,version);
        CREATE TABLE ci_concept_reasoning(id PRIMARY KEY,wait,note,thread,version);
        CREATE TABLE ci_concept_reasoning_source(receipt,slot,generation,native_id,revision,digest);
        CREATE TABLE ci_extended_synthesis(thread,start_version,from_count,through_count,receipt,note);
        CREATE TABLE ci_extended_decision_v1(receipt,seal,state,note);
        CREATE TABLE ci_extended_session(thread,start_version,total,candidate);
        CREATE TABLE ci_extended_gap(thread);
        CREATE TABLE ci_extended_deferred_v1(thread,version,review,fence,native_id,revision,receipt,slot,generation,note,digest);
        CREATE TABLE ci_extended_deferral_seal_v1(receipt,seal);
        CREATE TABLE ci_extended_retry_v1(thread,version,receipt,prior_start,prior_done,prior_deferred,review,basis_fence);
    """)
    records, prior = [], {}
    digest, basis = b"d"*32, b"b"*32
    next_id = 0
    def transport(data):
        payload = json.dumps(data)
        response = review_choice(payload, CANDIDATE, BASE, defer=True)
        assert response is not None, data
        records.append({"stage": "concept_reasoning", "request_elapsed_ns": len(records)*1_000_000,
                        "request": {"messages": [{"content": payload}]},
                        "response": {"message": {"content": response}}})
    def reason(note, wait=0):
        nonlocal next_id
        next_id += 1
        db.execute("INSERT INTO ci_concept_reasoning VALUES(?,?,?,?,?)", (next_id,wait,note,THREAD,next_id))
        return next_id
    def source(rid, event):
        db.execute("INSERT INTO ci_concept_reasoning_source VALUES(?,?,?,?,?,?)",
                   (rid,1,GEN,event,1,digest))
    db.execute("INSERT INTO ci_extended_session VALUES(?,?,?,?)", (THREAD,1,ROOTS,CANDIDATE))
    ordinal = 0
    for n in range(1, ROOTS+1):
        transport(retry_request(n-1, 1))
        event = BASE+n
        if n == DEFER_ORDINAL:
            rid = reason(DEFER)
            db.execute("INSERT INTO ci_extended_deferred_v1 VALUES(?,?,?,?,?,?,?,?,?,?,?)",
                       (THREAD,rid,basis,0,event,1,rid,1,GEN,DEFER,digest))
            db.execute("INSERT INTO ci_extended_deferral_seal_v1 VALUES(?,?)", (rid,SEAL))
            kind, note = "defer", DEFER
        else:
            rid = reason("Read this root.")
            ordinal += 1
            db.execute("INSERT INTO ci_extended_assessment VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
                       (THREAD,1,ordinal,event,1,rid,1,GEN,1,ASSESS,digest,rid))
            kind, note = "support", ASSESS
        source(rid,event)
        prior[n] = {"kind": kind, "note": note, "reasoning_receipt": rid, "source_revision": 1}
    transport(retry_request(ROOTS,1))
    retry = reason(RETRY)
    db.execute("INSERT INTO ci_extended_retry_v1 VALUES(?,?,?,?,?,?,?,?)",
               (THREAD,retry,retry,1,ROOTS-1,1,basis,0))
    start = retry+1
    db.execute("INSERT INTO ci_extended_session VALUES(?,?,?,?)", (THREAD,start,ROOTS,CANDIDATE))
    final_receipts = {}
    for n in range(1,ROOTS+1):
        transport(retry_request(n-1,2,prior[n]))
        rid = reason("Read this root.")
        final_receipts[BASE+n] = rid
        source(rid,BASE+n)
        db.execute("INSERT INTO ci_extended_assessment VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
                   (THREAD,start,n,BASE+n,1,rid,1,GEN,1,ASSESS,digest,rid))
    for page in range(PAGES):
        first, through = page*2,min(page*2+2,ROOTS)
        data = request(ROOTS,integrated=first)
        stage = data["extended_semantic_review"]
        stage.update(review_pass=2,retry_available=False)
        for row in stage["next_rationales"]:
            row["reasoning_receipt"] = final_receipts[row["native_event"]]
        transport(data)
        rid = reason("Integrate this page.")
        db.execute("INSERT INTO ci_extended_synthesis VALUES(?,?,?,?,?,?)",
                   (THREAD,start,first,through,rid,SYNTH))
    data = request(ROOTS,integrated=ROOTS)
    data["extended_semantic_review"].update(review_pass=2,retry_available=False)
    transport(data)
    rid = reason(ADOPT,1)
    db.execute("INSERT INTO ci_extended_decision_v1 VALUES(?,?,?,?)",(rid,SEAL,2,ADOPT))
    return records


class RetryTests(unittest.TestCase):
    def test_retry_choice_requires_disposition(self):
        choice = json.loads(review_choice(json.dumps(retry_request(DEFER_ORDINAL-1,1)),
                                          CANDIDATE,BASE,defer=True))
        self.assertEqual(choice["extended_review"]["kind"],"defer")
        bad = retry_request(ROOTS,1)
        bad["extended_semantic_review"]["retry_available"] = False
        self.assertIsNone(review_choice(json.dumps(bad),CANDIDATE,BASE,defer=True))
        bad = retry_request(DEFER_ORDINAL-1,2,{"kind":"support","note":ASSESS,
                                                   "reasoning_receipt":17,"source_revision":1})
        self.assertIsNone(review_choice(json.dumps(bad),CANDIDATE,BASE,defer=True))

    def test_first_process_cannot_advance_past_deferral(self):
        payload = json.dumps(retry_request(DEFER_ORDINAL-1,1))
        self.assertEqual(json.loads(deferred_restart_choice(payload,CANDIDATE,BASE,
            before_restart=True))["extended_review"]["kind"],"defer")
        payload = json.dumps(retry_request(DEFER_ORDINAL,1))
        self.assertEqual(deferred_restart_choice(payload,CANDIDATE,BASE,before_restart=True),"{}")
        self.assertEqual(json.loads(deferred_restart_choice(payload,CANDIDATE,BASE,
            before_restart=False))["extended_review"]["kind"],"support")

    def test_exact_deferral_cut_and_actual_restart_offer(self):
        with closing(sqlite3.connect(":memory:")) as db:
            records = fixture(db)
            final = verify_review(db,records,THREAD,CANDIDATE,BASE,GEN,defer=True)["retry"]
            db.executescript("""
                CREATE TABLE ci_thread(id,version);
                CREATE TABLE ci_concept_checkpoint(thread,version,candidate,digest);
                DELETE FROM ci_extended_assessment WHERE receipt>17;
                DELETE FROM ci_extended_session WHERE start_version<>1;
                DELETE FROM ci_extended_retry_v1;
                DELETE FROM ci_extended_synthesis;
                DELETE FROM ci_extended_decision_v1;
            """)
            db.execute("INSERT INTO ci_thread VALUES(?,?)",(THREAD,17))
            db.execute("INSERT INTO ci_concept_checkpoint VALUES(?,?,?,?)",(THREAD,17,CANDIDATE,b"b"*32))
            cut = deferred_restart_snapshot(db,THREAD,CANDIDATE,BASE,GEN)
            self.assertEqual(len(cut["assessed_prefix"]),16)
            self.assertEqual(cut["receipt"],17)
            for n, record in enumerate(records):
                record["phase"] = "initial_process" if n < DEFER_ORDINAL else "restart_process"
            observed = verify_deferred_restart(records,CANDIDATE,BASE,cut,cut,final)
            self.assertEqual(observed["next_native_event"],BASE+18)
            self.assertEqual(observed["deferral_offer_to_restart_offer_ms"],1)
            with self.assertRaises(AssertionError):
                verify_deferred_restart(records,CANDIDATE,BASE,cut,dict(cut,receipt=99),final)
            with self.assertRaises(AssertionError):
                verify_deferred_restart(records[:17]+records[18:],CANDIDATE,BASE,cut,cut,final)
            records[17]["phase"] = "initial_process"
            with self.assertRaises(AssertionError):
                verify_deferred_restart(records,CANDIDATE,BASE,cut,cut,final)
            db.execute("UPDATE ci_thread SET version=18")
            with self.assertRaises(AssertionError):
                deferred_restart_snapshot(db,THREAD,CANDIDATE,BASE,GEN)

    def test_two_pass_receipts_and_measured_offer_bounds(self):
        with closing(sqlite3.connect(":memory:")) as db:
            records = fixture(db)
            result = verify_review(db,records,THREAD,CANDIDATE,BASE,GEN,defer=True)
            retry = result["retry"]
            self.assertEqual((retry["first_pass_assessments"],retry["prior_dispositions_revisited"]),
                             (52,53))
            self.assertEqual(retry["deferred_event"],BASE+DEFER_ORDINAL)
            self.assertEqual(retry["timing"]["deferred_revisit_lower_ms"],53)
            self.assertEqual(retry["timing"]["deferred_revisit_upper_ms"],54)
            self.assertEqual(result["assessments"],ROOTS)
            self.assertEqual(result["synthesis_pages"],PAGES)
            timing = result["pass_timing"]
            self.assertEqual(timing["final_review_pass"], 2)
            self.assertEqual([p["first_root_offer_ns"] for p in timing["passes"]], [0,54_000_000])
            self.assertEqual([p["first_complete_offer_ns"] for p in timing["passes"]], [53_000_000,107_000_000])
            self.assertEqual([p["first_offer_to_completion_lower_ns"] for p in timing["passes"]], [52_000_000]*2)
            self.assertEqual([p["first_offer_to_completion_upper_ns"] for p in timing["passes"]], [53_000_000]*2)
            self.assertEqual(timing["synthesis_to_adoption_offer_ns"],27_000_000)

    def test_missing_retry_transport_or_mutated_prior_refused(self):
        with closing(sqlite3.connect(":memory:")) as db:
            records = fixture(db)
            with self.assertRaises(AssertionError):
                verify_review(db,records[:ROOTS]+records[ROOTS+1:],THREAD,CANDIDATE,BASE,GEN,defer=True)
            data = json.loads(records[ROOTS+DEFER_ORDINAL]["request"]["messages"][-1]["content"])
            data["extended_semantic_review"]["prior_disposition"]["reasoning_receipt"] += 1
            records[ROOTS+DEFER_ORDINAL]["request"]["messages"][-1]["content"] = json.dumps(data)
            with self.assertRaises(AssertionError):
                verify_review(db,records,THREAD,CANDIDATE,BASE,GEN,defer=True)

    def test_deferral_seal_and_retry_basis_required(self):
        for change in ("DELETE FROM ci_extended_deferral_seal_v1",
                       "UPDATE ci_extended_retry_v1 SET basis_fence=1"):
            with self.subTest(change=change),closing(sqlite3.connect(":memory:")) as db:
                records = fixture(db)
                db.execute(change)
                with self.assertRaises((AssertionError,ValueError)):
                    verify_review(db,records,THREAD,CANDIDATE,BASE,GEN,defer=True)


if __name__ == "__main__":
    unittest.main()
