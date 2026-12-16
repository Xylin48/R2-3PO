"""G08 layout routing and semantic acceptance checks (no core or model run)."""
from contextlib import closing
import ast
from copy import deepcopy
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory
import unittest

from r2_cognitive_workload_receipts import corpus_receipt, foreground_request, comparison_evidence

ROOT = Path(__file__).resolve().parent


def load_helpers():
    ns = {"Path": Path, "closing": closing, "PENDING": 1, "APPLIED": 2, "OBSOLETE": 3,
          "comparison_evidence": comparison_evidence,
          "ro": lambda path: sqlite3.connect(path.absolute().as_uri() + "?mode=ro", uri=True)}
    groups = {
        "r2_cognitive_layout_fixture.py": ("LAYOUTS", "PHYSICAL", "layout_flags", "physical_paths"),
        "r2_cognitive_mixed_extended.py": ("semantic_path", "adoption_state", "extended_status", "feedback_delivery"),
        "r2_cognitive_mixed_adoption_matrix.py": ("compare_trials",),
    }
    for filename, names in groups.items():
        source = ROOT / filename
        tree = ast.parse(source.read_text(encoding="utf-8"), filename=str(source))
        nodes = [node for node in tree.body if
                 (isinstance(node, ast.FunctionDef) and node.name in names) or
                 (isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id in names for t in node.targets))]
        exec(compile(ast.Module(body=nodes, type_ignores=[]), str(source), "exec"), ns)
        assert set(names) <= ns.keys()
    return ns


H = load_helpers()
LAYOUTS = H["LAYOUTS"]
GEN = b"g" * 16
TOKEN = b"q" * 16
DIGEST = b"d" * 32
QUERY = "A new preference: café."


def write(db_path, sql, inserts=()):
    db_path.parent.mkdir(parents=True, exist_ok=True)
    with closing(sqlite3.connect(db_path)) as db, db:
        db.executescript(sql)
        for statement, values in inserts:
            db.execute(statement, values)


class SemanticLayoutTests(unittest.TestCase):
    def test_actual_role_routing_and_feedback(self):
        for layout in LAYOUTS:
            with self.subTest(layout=layout), TemporaryDirectory() as directory:
                root = Path(directory)
                path = lambda role: H["semantic_path"](root, role, layout)
                # Create only each appropriate semantic owner. The split
                # canonical owner deliberately has no semantic tables.
                if layout == "four-file":
                    write(root / "cognitive-prepared/episodic.db", "CREATE TABLE decoy(id)")
                write(path("queue"), "CREATE TABLE ci_queue_meta(id,token);"
                      "CREATE TABLE ci_formation_offer(id,prior_id,state,candidate,generation,turn_id);",
                      [("INSERT INTO ci_queue_meta VALUES(1,?)", (TOKEN,)),
                       ("INSERT INTO ci_formation_offer VALUES(7,11,2,NULL,?,70)", (GEN,))])
                write(path("knowledge"), "CREATE TABLE ci_extended_result_v1(id);"
                      "CREATE TABLE ci_extended_delivery_source_v1(position);"
                      "CREATE TABLE ci_formation_result(candidate,prior_id,turn_id,queue,offer,generation,turn_revision,turn_digest);"
                      "CREATE TABLE ci_ref(id,generation,owner,native_id);"
                      "CREATE TABLE ci_candidate_cue(id,source,anchor,candidate,queue,offer);"
                      "CREATE TABLE ci_candidate_evidence(ev_rev,root_rev,ev_digest,root_digest,polarity,root,evidence,candidate);"
                      "INSERT INTO ci_extended_result_v1 VALUES(9);"
                      "INSERT INTO ci_extended_delivery_source_v1 VALUES(1);",
                      [("INSERT INTO ci_formation_result VALUES(3,11,12,?,1,?,1,?)", (TOKEN, GEN, DIGEST)),
                       ("INSERT INTO ci_formation_result VALUES(NULL,11,70,?,7,?,2,?)", (TOKEN, GEN, DIGEST)),
                       ("INSERT INTO ci_ref VALUES(1,?,2,11),(2,?,2,70)", (GEN, GEN)),
                       ("INSERT INTO ci_candidate_cue VALUES(8,2,1,3,?,7)", (TOKEN,)),
                       ("INSERT INTO ci_candidate_evidence VALUES(2,2,?,?,-1,2,2,3)", (DIGEST, DIGEST))])
                write(path("workspace"), "CREATE TABLE ci_extended_decision_v1(state);"
                      "INSERT INTO ci_extended_decision_v1 VALUES(2);"
                      "CREATE TABLE ci_concept_reasoning(id,status,revision,digest,quote_offset,quote_length,thread,version,generation,native_id,polarity);"
                      "CREATE TABLE ci_concept_checkpoint(thread,version,candidate);"
                      "CREATE TABLE ci_concept_reasoning_source(receipt,generation,native_id,slot,revision,digest);"
                      "CREATE TABLE ci_concept_comparison_receipt(receipt,slot,generation,native_id,candidate,cue,reason);"
                      "INSERT INTO ci_concept_checkpoint VALUES(1,2,3);",
                      [("INSERT INTO ci_concept_reasoning VALUES(4,2,2,?,0,?,1,2,?,70,-1)", (DIGEST, len(QUERY.encode()), GEN)),
                       ("INSERT INTO ci_concept_reasoning_source VALUES(4,?,70,1,2,?)", (GEN, DIGEST)),
                       ("INSERT INTO ci_concept_comparison_receipt VALUES(4,1,?,70,3,8,0)", (GEN,))])
                self.assertEqual(H["extended_status"](root, layout), (2, 1, 1))
                receipt = H["feedback_delivery"](root, GEN, 3, 70, QUERY, layout=layout)
                self.assertEqual(receipt, {"offer": 7, "anchor": 11, "event": 70, "cue": 8,
                                          "reasoning_receipt": 4, "source_revision": 2, "slot": 1})
                write(path("workspace"), "UPDATE ci_concept_reasoning SET status=1;")
                self.assertIsNone(H["feedback_delivery"](root, GEN, 3, 70, QUERY, layout=layout))
                write(path("workspace"), "UPDATE ci_concept_reasoning SET status=2,quote_length=1;")
                with self.assertRaises(AssertionError):
                    H["feedback_delivery"](root, GEN, 3, 70, QUERY, layout=layout)

    def test_no_disabled_or_unknown_semantic_owner(self):
        for role, layout in (("index", "four-file"), ("knowledge", "disabled"), ("workspace", "unknown")):
            with self.assertRaises(ValueError):
                H["semantic_path"](Path("/unused"), role, layout)

    def trial(self, layout, corrected=False):
        row = ("conversation", "conversation_turn", "r2_talk", QUERY, "reply")
        corpus = corpus_receipt({70: row}, {"foreground": {70}}, GEN)
        control = foreground_request({"model": "fixture", "options": {"num_ctx": 8192},
                                       "messages": [{"role": "user", "content": QUERY}]}, QUERY)
        return {"physical_layout": layout, "trial": layout, "enabled": True, "drain_observer": "poll",
                "common_manifest_sha256": "common", "initial_corpus": {"identity": "same"},
                "corpus": corpus, "foreground_requests": [control],
                "terminal": (3, 0, 0) if corrected else (2, 1, 53),
                "foreground_recall_receipt": None if corrected else {"candidate": 3, "result": 9, "event": 70},
                "feedback_revision_receipt": None if corrected else {"event": 70},
                "disputed_followup": None if corrected else {"candidate": 3, "result": 9, "event": 71},
                "progress": {"cohorts": {"foreground": {"remaining": 0}}},
                "closed_projection": {"acknowledged": 1, "applied": 1, "head": 1,
                                      "ack_digest": "x", "applied_digest": "x"} if layout == "four-file" else None}

    def test_adoption_matrix_requires_all_layouts_and_exact_controls(self):
        trials = [self.trial(layout) for layout in LAYOUTS]
        compare = H["compare_trials"]
        self.assertTrue(compare(trials, False)["matched_corpus_and_foreground_controls"])
        with self.assertRaises(ValueError):
            compare(trials[:2], False)
        for key, value in (("common_manifest_sha256", "different"),
                           ("initial_corpus", {"identity": "different"}),
                           ("terminal", (1, 1, 53)),
                           ("disputed_followup", {"candidate": 3, "result": 9, "event": 70}),
                           ("progress", {"cohorts": {"foreground": {"remaining": 1}}}),
                           ("closed_projection", {"acknowledged": 0, "applied": 1, "head": 1,
                                                  "ack_digest": "p", "applied_digest": "x"})):
            bad = deepcopy(trials)
            bad[1][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                compare(bad, False)
        bad = deepcopy(trials)
        bad[2]["foreground_requests"][0]["control_sha256"] = "different"
        with self.assertRaises(ValueError):
            compare(bad, False)

    def test_full_review_requires_matching_completed_native_receipts(self):
        trials = [self.trial(layout) for layout in LAYOUTS]
        compare = H["compare_trials"]
        with self.assertRaises(ValueError):
            compare(trials, False, full_review=True)
        for trial in trials:
            trial["full_host_review"] = {"assessments": 53, "synthesis_pages": 27,
                                         "roots": [[100+n, 1] for n in range(1, 54)],
                                         "synthesis_ranges": [[n, min(n+2, 53)] for n in range(0, 53, 2)],
                                         "candidate": 3}
        self.assertTrue(compare(trials, False, full_review=True)["matched_corpus_and_foreground_controls"])
        trials[2]["full_host_review"]["roots"][0] = [101, 2]
        with self.assertRaises(ValueError):
            compare(trials, False, full_review=True)

    def test_corrected_basis_never_publishes(self):
        trials = [self.trial(layout, corrected=True) for layout in LAYOUTS]
        self.assertTrue(H["compare_trials"](trials, True)["matched_corpus_and_foreground_controls"])
        trials[2]["terminal"] = (2, 1, 53)
        with self.assertRaises(ValueError):
            H["compare_trials"](trials, True)


if __name__ == "__main__":
    unittest.main()
