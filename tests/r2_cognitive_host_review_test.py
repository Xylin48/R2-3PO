"""Scoped host-review receipt checks; no native executable or model run."""
import json
import sqlite3
import unittest
from contextlib import closing

from r2_cognitive_host_review import review_choice, verify_review, review_pass_timing, ROOTS, PAGES, ASSESS, SYNTH, ADOPT

BASE, CANDIDATE, THREAD = 100, 2, 3
GEN = b"g" * 16
SEAL = b"s" * 32


def request(done, *, integrated=0):
    stage = {"distinct_native_roots": ROOTS, "unresolved_roots": 0, "deferred_roots": 0,
             "review_pass": 1, "explicitly_assessed": done, "visited_roots": done}
    data = {"candidate": CANDIDATE, "extended_semantic_review": stage, "utterances": []}
    if done < ROOTS:
        stage.update(target_available=True, next_native_event=BASE+done+1, assessment_slot=1)
        data["utterances"] = [{"slot": 1, "native_event": BASE+done+1, "source_revision": 1,
                              "user_text": f"reported preference {done+1}"}]
    else:
        stage.update(integrated_rationales=integrated, synthesis_complete=integrated == ROOTS,
                     previous_synthesis=SYNTH,
                     next_rationales=[{"native_event": BASE+n, "source_revision": 1,
                                       "reasoning_receipt": n, "kind": "support",
                                       "prior_interpretation": ASSESS}
                                      for n in range(integrated+1, min(integrated+3, ROOTS+1))])
        if integrated == ROOTS:
            stage["adoption_seal"] = SEAL.hex()
    return data


def observed(data):
    payload = json.dumps(data)
    response = review_choice(payload, CANDIDATE, BASE)
    assert response is not None
    return {"stage": "concept_reasoning", "request": {"messages": [{"content": payload}]},
            "response": {"message": {"content": response}}}


def fixture(db):
    db.executescript("""
        CREATE TABLE ci_extended_assessment(thread,ordinal,native_id,revision,receipt,slot,generation,kind,note,digest);
        CREATE TABLE ci_concept_reasoning(id PRIMARY KEY,wait,note,thread);
        CREATE TABLE ci_concept_reasoning_source(receipt,slot,generation,native_id,revision,digest);
        CREATE TABLE ci_extended_synthesis(thread,from_count,through_count,receipt,note);
        CREATE TABLE ci_extended_decision_v1(receipt,seal,state,note);
    """)
    records = []
    for n in range(1, ROOTS+1):
        db.execute("INSERT INTO ci_extended_assessment VALUES(?,?,?,?,?,?,?,?,?,?)",
                   (THREAD,n,BASE+n,1,n,1,GEN,1,ASSESS,b"d"*32))
        db.execute("INSERT INTO ci_concept_reasoning VALUES(?,?,?,?)", (n,0,"Read this root.",THREAD))
        db.execute("INSERT INTO ci_concept_reasoning_source VALUES(?,?,?,?,?,?)",
                   (n,1,GEN,BASE+n,1,b"d"*32))
        records.append(observed(request(n-1)))
    for page in range(PAGES):
        first, through, rid = page*2, min(page*2+2,ROOTS), ROOTS+page+1
        db.execute("INSERT INTO ci_extended_synthesis VALUES(?,?,?,?,?)", (THREAD,first,through,rid,SYNTH))
        db.execute("INSERT INTO ci_concept_reasoning VALUES(?,?,?,?)", (rid,0,"Integrate this page.",THREAD))
        records.append(observed(request(ROOTS,integrated=first)))
    rid = ROOTS+PAGES+1
    db.execute("INSERT INTO ci_extended_decision_v1 VALUES(?,?,?,?)", (rid,SEAL,2,ADOPT))
    db.execute("INSERT INTO ci_concept_reasoning VALUES(?,?,?,?)", (rid,1,ADOPT,THREAD))
    records.append(observed(request(ROOTS,integrated=ROOTS)))
    for i, record in enumerate(records):
        record["request_elapsed_ns"] = i * 1_000_000
    return records


class HostReviewTests(unittest.TestCase):
    def test_exact_offered_root_required(self):
        data = request(0)
        self.assertIsNotNone(review_choice(json.dumps(data), CANDIDATE, BASE))
        data["utterances"][0]["user_text"] = "assistant interpretation"
        self.assertIsNone(review_choice(json.dumps(data), CANDIDATE, BASE))

    def test_complete_review_and_explicit_offer_required(self):
        data = request(ROOTS, integrated=ROOTS)
        choice = json.loads(review_choice(json.dumps(data), CANDIDATE, BASE))
        self.assertEqual(choice["knowledge"]["seal"], SEAL.hex())
        data["extended_semantic_review"]["adoption_seal"] = "not-an-offer"
        self.assertIsNone(review_choice(json.dumps(data), CANDIDATE, BASE))
        data = request(ROOTS, integrated=0)
        data["extended_semantic_review"]["next_rationales"].pop()
        self.assertIsNone(review_choice(json.dumps(data), CANDIDATE, BASE))

    def test_complete_persisted_review_and_transport(self):
        with closing(sqlite3.connect(":memory:")) as db:
            records = fixture(db)
            result = verify_review(db, records, THREAD, CANDIDATE, BASE, GEN)
            self.assertEqual((result["assessments"], result["synthesis_pages"]), (53,27))
            self.assertEqual(result["roots"][0], [101,1])
            timing = result["pass_timing"]
            self.assertEqual(timing["passes"], [{"review_pass": 1, "root_offers": ROOTS,
                "first_root_offer_ns": 0, "last_root_offer_ns": 52_000_000,
                "first_complete_offer_ns": 53_000_000, "first_offer_to_completion_lower_ns": 52_000_000,
                "first_offer_to_completion_upper_ns": 53_000_000}])
            self.assertEqual(timing["synthesis_to_adoption_offer_ns"], 27_000_000)

    def test_pass_timing_requires_ordered_complete_offers(self):
        with closing(sqlite3.connect(":memory:")) as db:
            records = fixture(db)
            for position in (0, ROOTS-1, ROOTS, len(records)-1):
                with self.subTest(position=position), self.assertRaises(ValueError):
                    review_pass_timing(records[:position]+records[position+1:], CANDIDATE, BASE)
            for bad in (None, True, -1, 1):
                changed = [dict(r) for r in records]
                changed[3]["request_elapsed_ns"] = bad
                with self.subTest(bad=bad), self.assertRaises(ValueError):
                    review_pass_timing(changed, CANDIDATE, BASE)
            # Repeated offers are not new roots; a delayed repeat cannot
            # shorten the observed first-to-visible interval.
            repeated = dict(records[0], request_elapsed_ns=500_000)
            result = review_pass_timing([records[0], repeated, *records[1:]], CANDIDATE, BASE)
            self.assertEqual(result["passes"][0]["root_offers"], ROOTS)
            self.assertEqual(result["passes"][0]["first_offer_to_completion_upper_ns"], 53_000_000)

    def test_missing_observed_choice_is_not_acceptance(self):
        with closing(sqlite3.connect(":memory:")) as db:
            records = fixture(db)
            for position in (0, ROOTS, len(records)-1):
                with self.subTest(position=position), self.assertRaises(AssertionError):
                    verify_review(db, records[:position]+records[position+1:], THREAD, CANDIDATE, BASE, GEN)

    def test_invalid_persisted_source_and_seal_refused(self):
        for mutation in ("UPDATE ci_concept_reasoning_source SET revision=2 WHERE receipt=1",
                         "UPDATE ci_extended_decision_v1 SET seal=zeroblob(32)",
                         "UPDATE ci_extended_decision_v1 SET state=1"):
            with self.subTest(mutation=mutation), closing(sqlite3.connect(":memory:")) as db:
                records = fixture(db)
                db.execute(mutation)
                with self.assertRaises(AssertionError):
                    verify_review(db, records, THREAD, CANDIDATE, BASE, GEN)


if __name__ == "__main__":
    unittest.main()
