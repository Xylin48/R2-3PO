#!/usr/bin/env python3
"""Component regressions for the mixed extended feedback test oracle.

These reduced, disposable SQLite schemas test the observer, not the
production schemas, native writer, scheduler or language-model semantics.
Run directly with python3; no R2 executable or model is required.
"""
from contextlib import closing
from copy import deepcopy
import json
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_mixed_extended import (
    FEEDBACK_QUERY, REASONING_PREFIX, feedback_choice, feedback_choice_from_native, feedback_delivery,
    verify_feedback_model_input,
)

CANDIDATE, EVENT, ANCHOR, CUE = 4, 77, 1, 12
GENERATION, TOKEN, DIGEST = b"g" * 16, b"t" * 16, b"d" * 32
ANCHOR_TEXT = "reported preference 1"
QUERY = FEEDBACK_QUERY


def reasoning_input() -> dict:
    return {
        "candidate": CANDIDATE, "adoption_state": "reconsider",
        "observed_contradicting_roots": 0, "selected_comparison_cue": CUE,
        "comparison_attention": "supplied utterance",
        "utterances": [{
            "native_event": EVENT, "source_revision": 1, "user_text": QUERY,
            "retrieval_comparison": True, "rotating_comparison": True, "slot": 2,
        }],
    }


def scripted(data) -> dict | None:
    result = feedback_choice(json.dumps(data), CANDIDATE, QUERY, EVENT)
    return json.loads(result) if result is not None else None


def request(policy: str, data: dict) -> dict:
    return {"messages": [{"role": "system", "content": policy},
                         {"role": "user", "content": json.dumps(data)}]}


class FeedbackInputTest(unittest.TestCase):
    def test_exact_choice(self):
        self.assertEqual(scripted(reasoning_input())["classification"],
                         {"slot": 2, "polarity": -1, "quote": QUERY})

    def test_wrong_selection(self):
        for key, value in (
            ("candidate", 5), ("adoption_state", "disputed"),
            ("observed_contradicting_roots", 1), ("observed_contradicting_roots", "1"),
            ("observed_contradicting_roots", -1), ("observed_contradicting_roots", True),
            ("selected_comparison_cue", 0), ("selected_comparison_cue", True),
            ("comparison_attention", "not supplied within this input budget"),
            ("utterances", []),
            ("utterances", reasoning_input()["utterances"] * 2),
        ):
            with self.subTest(key=key, value=value):
                data = reasoning_input()
                data[key] = value
                result = scripted(data)
                self.assertTrue(result is None or result["classification"] is None)

    def test_wrong_utterance(self):
        for key, value in (
            ("native_event", EVENT - 1), ("user_text", QUERY + " extra"),
            ("retrieval_comparison", False), ("rotating_comparison", False),
            ("slot", 0), ("slot", 4), ("slot", True), ("source_revision", 0),
            ("source_revision", "1"), ("source_revision", None),
        ):
            with self.subTest(key=key, value=value):
                data = reasoning_input()
                data["utterances"][0][key] = value
                self.assertIsNone(scripted(data)["classification"])
        self.assertIsNone(feedback_choice("{", CANDIDATE, QUERY, EVENT))
        self.assertIsNone(scripted([]))

    def test_actual_model_inputs(self):
        receipt = {"anchor": ANCHOR, "event": EVENT, "cue": CUE, "source_revision": 1, "slot": 2}
        formation = {"prior_event": ANCHOR, "prior_user_text": ANCHOR_TEXT,
                     "current_event": EVENT, "current_user_text": QUERY}
        inputs = [request("Consider whether these two historical utterances", formation),
                  request(REASONING_PREFIX, reasoning_input())]
        verify_feedback_model_input(inputs, receipt, CANDIDATE, QUERY, ANCHOR_TEXT)
        row = reasoning_input()["utterances"][0]
        for index, key, value in (
            (0, "prior_event", 2), (0, "prior_user_text", "wrong text"),
            (0, "current_event", EVENT + 1), (0, "current_user_text", "wrong text"),
            (1, "candidate", CANDIDATE + 1), (1, "selected_comparison_cue", CUE + 1),
            (1, "utterances", [dict(row, source_revision=2)]),
            (1, "utterances", [dict(row, slot=3)]),
            (1, "utterances", [dict(row, rotating_comparison=False)]),
        ):
            with self.subTest(index=index, key=key, value=value):
                changed = deepcopy(inputs)
                data = json.loads(changed[index]["messages"][-1]["content"])
                data[key] = value
                changed[index]["messages"][-1]["content"] = json.dumps(data)
                with self.assertRaises(AssertionError):
                    verify_feedback_model_input(changed, receipt, CANDIDATE, QUERY, ANCHOR_TEXT)


class NativeFeedbackChoiceTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.workspace = Path(temp.name)
        (self.workspace / "R2").mkdir()
        self.db = sqlite3.connect(self.workspace / "R2" / "r2_memory.db")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA journal_mode=WAL")
        self.db.executescript("""
            CREATE TABLE r2_ci_store_identity(id,generation);
            CREATE TABLE r2_log_events(id);
            CREATE TABLE r2_log_conversations(event_id,user_text,assistant_text);
        """)
        with self.db:
            self.db.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (GENERATION,))

    def choice(self, data=None, generation=GENERATION):
        data = reasoning_input() if data is None else data
        result = feedback_choice_from_native(json.dumps(data), self.workspace, generation,
                                             CANDIDATE, QUERY, "Actual reply")
        return json.loads(result) if result is not None else None

    def turn(self, event=EVENT, text=QUERY, reply="Actual reply"):
        self.db.execute("INSERT INTO r2_log_events VALUES(?)", (event,))
        self.db.execute("INSERT INTO r2_log_conversations VALUES(?,?,?)", (event, text, reply))

    def test_before_foreground_observer(self):
        # Separate reader sees only committed native evidence, even
        # when the fixture callback is installed before sending the turn.
        self.assertIsNone(self.choice())
        self.db.execute("BEGIN")
        self.turn()
        self.assertIsNone(self.choice())
        self.db.commit()
        self.assertEqual(self.choice()["classification"],
                         {"slot": 2, "polarity": -1, "quote": QUERY})

    def test_wrong_event_and_text(self):
        with self.db:
            self.turn(event=EVENT + 1)
        self.assertIsNone(self.choice()["classification"])
        data = reasoning_input()
        data["utterances"][0]["native_event"] = EVENT + 1
        self.assertEqual(self.choice(data)["classification"]["polarity"], -1)
        with self.db:
            self.db.execute("UPDATE r2_log_conversations SET user_text='different'")
        self.assertIsNone(self.choice(data))

    def test_missing_event_owner(self):
        with self.db:
            self.turn()
            self.db.execute("DELETE FROM r2_log_events")
        self.assertIsNone(self.choice())

    def test_duplicate_turn_and_wrong_reply(self):
        with self.db:
            self.turn(reply="Wrong reply")
        with self.assertRaises(AssertionError):
            self.choice()
        with self.db:
            self.db.execute("UPDATE r2_log_conversations SET assistant_text='Actual reply'")
            self.turn(event=EVENT + 1)
        with self.assertRaises(AssertionError):
            self.choice()

    def test_generation_change(self):
        with self.db:
            self.turn()
            self.db.execute("UPDATE r2_ci_store_identity SET generation=?", (TOKEN,))
        with self.assertRaises(AssertionError):
            self.choice()
        self.assertEqual(self.choice(generation=TOKEN)["classification"]["polarity"], -1)


class FeedbackReceiptTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.workspace = Path(temp.name)
        self.queue = self.workspace / "cognitive-queue.db"
        self.index = self.workspace / "cognitive-index.db"
        self.work = self.workspace / "cognitive-workspace.db"
        self.schema(self.queue, """
            CREATE TABLE ci_queue_meta(id,token);
            CREATE TABLE ci_formation_offer(id,generation,prior_id,turn_id,state,candidate);
        """)
        self.schema(self.index, """
            CREATE TABLE ci_formation_result(queue,offer,generation,prior_id,turn_id,turn_revision,turn_digest,candidate);
            CREATE TABLE ci_ref(id,generation,owner,native_id);
            CREATE TABLE ci_candidate_cue(id,candidate,source,anchor,queue,offer);
            CREATE TABLE ci_candidate_evidence(candidate,evidence,root,ev_rev,root_rev,ev_digest,root_digest,polarity);
        """)
        self.schema(self.work, """
            CREATE TABLE ci_concept_reasoning(id,thread,version,status,revision,digest,quote_offset,quote_length,generation,native_id,polarity);
            CREATE TABLE ci_concept_checkpoint(thread,version,candidate);
            CREATE TABLE ci_concept_reasoning_source(receipt,generation,native_id,slot,revision,digest);
            CREATE TABLE ci_concept_comparison_receipt(receipt,slot,generation,native_id,candidate,cue,reason);
        """)
        self.sql(self.queue, "INSERT INTO ci_queue_meta VALUES(1,?)", TOKEN)

    @staticmethod
    def schema(path, statements):
        with closing(sqlite3.connect(path)) as db, db:
            db.executescript(statements)

    @staticmethod
    def sql(path, statement, *args):
        with closing(sqlite3.connect(path)) as db, db:
            db.execute(statement, args)

    def observe(self):
        return feedback_delivery(self.workspace, GENERATION, CANDIDATE, EVENT, QUERY)

    def assert_incomplete(self):
        try:
            result = self.observe()
        except (AssertionError, ValueError):
            return
        self.assertIsNone(result)

    def test_delivery_and_corruption(self):
        self.assertIsNone(self.observe())
        self.sql(self.queue, "INSERT INTO ci_formation_offer VALUES(8,?,1,?,1,NULL)", GENERATION, EVENT)
        self.sql(self.index, "INSERT INTO ci_formation_result VALUES(?,1,?,1,2,1,?,?)",
                 TOKEN, GENERATION, DIGEST, CANDIDATE)
        self.assertIsNone(self.observe())
        self.sql(self.queue, "UPDATE ci_formation_offer SET prior_id=3")
        self.assert_incomplete()
        self.sql(self.queue, "UPDATE ci_formation_offer SET prior_id=1,state=2")
        self.assert_incomplete()
        self.sql(self.index, "INSERT INTO ci_formation_result VALUES(?,8,?,1,?,1,?,NULL)",
                 TOKEN, GENERATION, EVENT, DIGEST)
        self.assertIsNone(self.observe())
        self.sql(self.index, "INSERT INTO ci_ref VALUES(100,?,2,1)", GENERATION)
        self.sql(self.index, "INSERT INTO ci_ref VALUES(101,?,2,?)", GENERATION, EVENT)
        self.sql(self.index, "INSERT INTO ci_candidate_cue VALUES(12,?,101,100,?,8)", CANDIDATE, TOKEN)
        self.assertIsNone(self.observe())
        self.sql(self.index, "INSERT INTO ci_candidate_evidence VALUES(?,101,101,1,1,?,?,-1)",
                 CANDIDATE, DIGEST, DIGEST)
        self.assertIsNone(self.observe())
        self.sql(self.work, "INSERT INTO ci_concept_reasoning VALUES(16,20,2,1,1,?,0,?,?,?,-1)",
                 DIGEST, len(QUERY.encode()), GENERATION, EVENT)
        self.sql(self.work, "INSERT INTO ci_concept_checkpoint VALUES(20,2,?)", CANDIDATE)
        self.sql(self.work, "INSERT INTO ci_concept_reasoning_source VALUES(16,?,?,2,1,?)",
                 GENERATION, EVENT, DIGEST)
        self.sql(self.work, "INSERT INTO ci_concept_comparison_receipt VALUES(16,2,?,?,?,12,0)",
                 GENERATION, EVENT, CANDIDATE)
        self.assertIsNone(self.observe())
        self.sql(self.work, "UPDATE ci_concept_reasoning SET status=2")
        expected = {"offer": 8, "anchor": 1, "event": EVENT, "cue": CUE,
                    "reasoning_receipt": 16, "source_revision": 1, "slot": 2}
        self.assertEqual(self.observe(), expected)
        for path, table, column, wrong, right in (
            (self.queue, "ci_formation_offer", "state", 3, 2),
            (self.index, "ci_candidate_evidence", "polarity", 1, -1),
            (self.index, "ci_candidate_evidence", "root_rev", 2, 1),
            (self.index, "ci_candidate_evidence", "root", 100, 101),
            (self.index, "ci_candidate_evidence", "ev_digest", b"x" * 32, DIGEST),
            (self.work, "ci_concept_reasoning", "quote_offset", 1, 0),
            (self.work, "ci_concept_reasoning", "quote_length", 1, len(QUERY.encode())),
            (self.work, "ci_concept_reasoning_source", "revision", 2, 1),
            (self.work, "ci_concept_comparison_receipt", "cue", 13, CUE),
            (self.work, "ci_concept_comparison_receipt", "reason", 1, 0),
            (self.work, "ci_concept_comparison_receipt", "native_id", EVENT - 1, EVENT),
        ):
            with self.subTest(table=table, column=column):
                self.sql(path, f"UPDATE {table} SET {column}=?", wrong)
                self.assert_incomplete()
                self.sql(path, f"UPDATE {table} SET {column}=?", right)
                self.assertEqual(self.observe(), expected)
        self.sql(self.index, "INSERT INTO ci_candidate_evidence SELECT * FROM ci_candidate_evidence")
        self.assert_incomplete()


if __name__ == "__main__":
    unittest.main()
