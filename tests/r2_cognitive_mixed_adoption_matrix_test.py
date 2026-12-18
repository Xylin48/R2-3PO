"""G08 layout routing and semantic acceptance checks (no core or model run)."""
from contextlib import closing
import ast
from copy import deepcopy
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory
import unittest

from r2_cognitive_workload_receipts import corpus_receipt, foreground_request, comparison_evidence
from r2_cognitive_semantic_backlog import valid_report as valid_semantic_backlog
from r2_cognitive_semantic_backlog_test import empty_report
from r2_cognitive_reasoning_observation import valid_reasoning_observation, has_completed_review_offer
from r2_cognitive_reasoning_observation_test import empty_model_observation, full_review_model

ROOT = Path(__file__).resolve().parent


def load_helpers():
    ns = {"Path": Path, "closing": closing, "sqlite3": sqlite3, "PENDING": 1, "APPLIED": 2, "OBSOLETE": 3,
          "comparison_evidence": comparison_evidence, "foreground_request": foreground_request,
          "valid_semantic_backlog": valid_semantic_backlog,
          "valid_reasoning_observation": valid_reasoning_observation, "has_completed_review_offer": has_completed_review_offer,
          "ro": lambda path: sqlite3.connect(path.absolute().as_uri() + "?mode=ro", uri=True)}
    groups = {
        "r2_cognitive_layout_fixture.py": ("LAYOUTS", "PHYSICAL", "layout_flags", "physical_paths"),
        "r2_cognitive_compatibility.py": ("native_snapshot",),
        "r2_cognitive_mixed_extended.py": ("semantic_path", "adoption_state", "extended_status", "feedback_delivery",
            "MALFORMED_SOURCE_PREFIX", "MALFORMED_SOURCE", "source_basis_receipt",
            "expected_seed_rows", "inject_seed_source_fault", "verify_source_fault", "verify_fault_conversations"),
        "r2_cognitive_mixed_adoption_matrix.py": ("compare_trials", "verify_foreground_transport"),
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
                "post_fault_native_conversations": {"sequences": {"r2_log_events": 70}, "records": []},
                "initial_native_conversations": {"sequences": {"r2_log_events": 70}, "records": []},
                "semantic_backlog": empty_report(layout,True),
                "model_observation": empty_model_observation(),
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
                           ("semantic_backlog", None),
                           ("model_observation", None),
                           ("initial_corpus", {"identity": "different"}),
                           ("post_fault_native_conversations", {"sequences": {}, "records": []}),
                           ("initial_native_conversations", {"sequences": {}, "records": []}),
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

    def test_retained_foreground_controls_bind_exact_native_turns(self):
        verify = H["verify_foreground_transport"]
        records, controls, rows = [], [], {}
        for n, (marker, reply) in enumerate((("First turn", "first reply"),
                                            ("Restarted turn", "second reply"))):
            request = {"model": "fixture", "options": {"num_ctx": 8192},
                       "messages": [{"role": "user", "content": marker}]}
            controls.append(foreground_request(request, marker))
            records.append({"phase": "restart_process" if n else "initial_process",
                            "stage": "foreground_answer", "request": request,
                            "response": {"message": {"content": reply}}})
            rows[10 + n * 2] = ("conversation", "conversation_turn", "r2_talk", marker, reply)
        verify(records, controls, rows, [10, 12], {10})
        with self.assertRaisesRegex(ValueError, "foreground request inventory differs"):
            verify(records, controls[::-1], rows, [10, 12], {10})
        with self.assertRaisesRegex(ValueError, "foreground request inventory differs"):
            verify(records + [records[1]], controls, rows, [10, 12], {10})
        with self.assertRaisesRegex(ValueError, "foreground native exchanges differ"):
            verify(records, controls, rows, [10], {10})
        changed = dict(rows)
        changed[12] = (*rows[12][:-1], "unobserved reply")
        with self.assertRaisesRegex(ValueError, "foreground native exchanges differ"):
            verify(records, controls, changed, [10, 12], {10})
        changed = deepcopy(records)
        changed[1]["response"] = None
        with self.assertRaisesRegex(ValueError, "incomplete mixed-adoption foreground exchange"):
            verify(changed, controls, rows, [10, 12], {10})

        with self.assertRaisesRegex(ValueError, "foreground restart boundary differs"):
            verify(records, controls, rows, [10, 12], {10, 12})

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
            trial["model_observation"] = full_review_model()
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

    def private_seed(self, root):
        path = root / "R2/r2_memory.db"
        write(path, """
            CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB);
            CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,category TEXT,event_type TEXT,source TEXT);
            CREATE TABLE r2_log_conversations(event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),
                                               user_text TEXT,assistant_text TEXT);
            CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id));
            INSERT INTO r2_log_events VALUES(10,'conversation','conversation_turn','r2_talk'),
                                           (11,'conversation','conversation_turn','r2_talk');
            INSERT INTO r2_log_conversations VALUES(10,'reported preference 1','assistant interpretation'),
                                                  (11,'reported preference 2','assistant interpretation');
            INSERT INTO r2_sensory_journal VALUES(11);
            """, [("INSERT INTO r2_ci_store_identity VALUES(1,?)", (GEN,))])
        return path, H["native_snapshot"](root)[0]

    def test_private_fault_exact_mutation_and_rollback(self):
        for fault in ("corrected", "missing", "malformed"):
            with self.subTest(fault=fault), TemporaryDirectory() as directory:
                root = Path(directory)
                path, before = self.private_seed(root)
                original = path.read_bytes()
                # Reject any incorrect selected source before a write.
                with self.assertRaises(ValueError):
                    H["inject_seed_source_fault"](root, 11, before, GEN, fault)
                self.assertEqual(path.read_bytes(), original)
                expected = H["expected_seed_rows"](before, 10, fault)
                actual = H["inject_seed_source_fault"](root, 10, before, GEN, fault)
                self.assertEqual(actual, expected)
                self.assertEqual(H["native_snapshot"](root), (expected, GEN))
                self.assertEqual(actual[11], before[11])
                if fault == "missing":
                    self.assertNotIn(10, actual)
                    with closing(sqlite3.connect(path)) as db:
                        self.assertEqual(db.execute("SELECT id FROM r2_log_events").fetchall(), [(11,)])
                elif fault == "malformed":
                    self.assertEqual(actual[10][-2], H["MALFORMED_SOURCE"])
                    self.assertIn("\0", actual[10][-2])
                else:
                    self.assertEqual(actual[10][-1], "Corrected historical interpretation.")
        with TemporaryDirectory() as directory:
            root = Path(directory)
            path, before = self.private_seed(root)
            with closing(sqlite3.connect(path)) as db, db:
                db.executescript("CREATE TABLE dependent(event INTEGER REFERENCES r2_log_events(id) ON DELETE CASCADE);"
                                 "INSERT INTO dependent VALUES(10);")
            with self.assertRaisesRegex(ValueError, "unrelated"):
                H["inject_seed_source_fault"](root, 10, before, GEN, "missing")
            self.assertEqual(H["native_snapshot"](root), (before, GEN))
            with closing(sqlite3.connect(path)) as db:
                self.assertEqual(db.execute("SELECT event FROM dependent").fetchall(), [(10,)])

    def test_selected_source_fault_preserves_native_allocation(self):
        verify = H["verify_fault_conversations"]
        original = {"sequences": {"r2_log_events": 11, "r2_log_conversations": 2},
                    "records": [
                        {"event_id": 10, "archive_id": 1, "pending": False,
                         "immutable_sha256": "a"*64, "memory_saved": 0},
                        {"event_id": 11, "archive_id": 2, "pending": False,
                         "immutable_sha256": "b"*64, "memory_saved": 0}]}
        verify(original, deepcopy(original), 10, None)
        for kind in ("corrected", "malformed", "missing"):
            observed = deepcopy(original)
            if kind == "missing":
                del observed["records"][0]
            else:
                observed["records"][0]["immutable_sha256"] = "c"*64
            verify(original, observed, 10, kind)
            unrelated = deepcopy(observed)
            unrelated["records"][-1]["immutable_sha256"] = "d"*64
            with self.assertRaises(ValueError):
                verify(original, unrelated, 10, kind)
            reallocated = deepcopy(observed)
            reallocated["sequences"]["r2_log_events"] += 1
            with self.assertRaises(ValueError):
                verify(original, reallocated, 10, kind)
            if kind != "missing":
                observed["records"][0]["archive_id"] = 3
                with self.assertRaises(ValueError):
                    verify(original, observed, 10, kind)

    def test_source_fault_receipt_uses_canonical_owner_and_exact_revision(self):
        for layout in LAYOUTS:
            with self.subTest(layout=layout), TemporaryDirectory() as directory:
                root = Path(directory)
                paths = H["physical_paths"](layout)
                role = "combined" if layout == "one-file" else "episodic" if layout == "four-file" else "index"
                path = root / paths[role]
                write(path, "CREATE TABLE ci_source_revision(generation,owner,native_id,observation,revision,status,known,digest);",
                      [("INSERT INTO ci_source_revision VALUES(?,2,10,4,1,1,1,?)", (GEN, DIGEST))])
                if layout == "four-file":
                    write(root / paths["knowledge"], "CREATE TABLE decoy(id)")
                before = H["source_basis_receipt"](root, layout, GEN, 10)
                write(path, "UPDATE ci_source_revision SET observation=5,revision=2,status=2,known=2,digest=NULL;")
                after = H["source_basis_receipt"](root, layout, GEN, 10)
                self.assertEqual(H["verify_source_fault"](before, after, "missing")["after"], after)
                with self.assertRaises(ValueError):
                    H["verify_source_fault"](before, dict(after, revision=1), "missing")
                with self.assertRaises(ValueError):
                    H["verify_source_fault"](before, dict(after, status=5), "missing")
                changed = dict(after, known=1, status=1, digest=(b"e"*32).hex())
                self.assertEqual(H["verify_source_fault"](before, changed, "malformed")["kind"], "malformed")

    def test_matched_fault_receipt_cannot_be_omitted_or_diverge(self):
        compare = H["compare_trials"]
        for fault, flag in (("missing", "current_receipt_absent"), ("malformed", "malformed_context_excluded")):
            trials = [self.trial(layout, corrected=True) for layout in LAYOUTS]
            before = {"event": 10, "generation": GEN.hex(), "observation": 4, "revision": 1,
                      "status": 1, "known": 1, "digest": DIGEST.hex()}
            after = dict(before, observation=5, revision=2, status=2 if fault == "missing" else 1,
                         known=2 if fault == "missing" else 1,
                         digest=None if fault == "missing" else (b"e"*32).hex())
            for trial in trials:
                trial["source_fault"] = {"kind": fault, "before": dict(before), "after": dict(after), flag: True}
            self.assertTrue(compare(trials, True, source_fault=fault)["matched_corpus_and_foreground_controls"])
            bad = deepcopy(trials)
            bad[-1]["source_fault"][flag] = False
            with self.assertRaises(ValueError):
                compare(bad, True, source_fault=fault)
            bad = deepcopy(trials)
            bad[-1]["source_fault"]["after"]["revision"] += 1
            with self.assertRaises(ValueError):
                compare(bad, True, source_fault=fault)


if __name__ == "__main__":
    unittest.main()
