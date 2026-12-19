"""Private retained fixtures and real loopback HTTP; no R2 or real model."""
from copy import deepcopy
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import hashlib
import shutil
import sqlite3
import json
from pathlib import Path
import tempfile
import threading
import unittest

from r2_cognitive_model_observation import (ModelObservation, ORIGINAL_CONVERSATION_OPENING,
    canonical_bytes, transcript_receipt)
from r2_cognitive_compatibility_common import BASELINE
from r2_cognitive_cross_revision_plan import cross_revision_plan
from r2_cognitive_model_quality import prepare, summarize_review
from r2_cognitive_model_replay import (LAYOUTS, load_matrix, model_identity, replay,
                                      response_measurement, select_requests)
from r2_cognitive_workload_receipts import corpus_receipt, foreground_request
from r2_cognitive_workload_scenarios import HISTORICAL, scenario_plan, scenario_receipt
from r2_cognitive_native_conversation_receipt import native_conversation_receipt
from r2_cognitive_native_conversation_receipt_test import SCHEMA

MODEL = "llama3.1:8b"
DIGEST = "a" * 64
TAGS = {"models": [{"name": MODEL, "digest": DIGEST, "details": {"quantization_level": "Q4_K_M"}}]}
REPLY = "scripted reply"
GEN = b"g" * 16


def native_row(user, reply):
    return ("conversation", "conversation_turn", "r2_talk", user, reply)


def write_native(workspace, rows):
    """Existing replay regression's private native evidence, not a host verdict."""
    path = workspace / "R2/r2_memory.db"
    path.parent.mkdir(parents=True)
    with closing(sqlite3.connect(path)) as db, db:
        db.executescript(SCHEMA)
        db.execute("CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB)")
        db.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (GEN,))
        for event, (category, kind, source, user, reply) in sorted(rows.items()):
            db.execute("INSERT INTO r2_log_events(id,utc_time,local_time,monotonic_ms,category,event_type,"
                       "summary,details,source) VALUES(?,'utc','local',1,?,?, 'fixture',?,?)",
                       (event, category, kind, user + "\\n" + reply, source))
            db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?)",
                       (event, user, reply))
    return native_conversation_receipt(workspace)


class ReplayTests(unittest.TestCase):
    restart = False

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name) / "workload"
        self.root.mkdir()
        self.output = self.root.parent / "output"
        self.output.mkdir()
        self.payloads = []
        self.plan = scenario_plan(6, True, restart=self.restart)
        report = {"status": "failed", "configuration": {"repeat": 1, "drain_observer": "poll",
                  "layout_matrix": True, "scenario_mix": True, "turns": 6, "history": 2,
                  "restart_before_drain": self.restart, "restart_foreground": self.restart},
                  "execution": {"planned": []}, "results": [],
                  "common_template": {"manifest_sha256": "b" * 64}}
        common = {1: native_row("Original common input", REPLY)}
        common_receipt = write_native(self.root / "common-source/workspace", common)
        report["common_template"].update(native_generation=GEN.hex(), initial_native_rows=len(common),
                                         native_conversations=common_receipt, pending_ids=[])
        sources = {i: {"event": i + 2, "user": pair[0], "reply": pair[1]} for i, pair in HISTORICAL.items()}
        historical = {item["event"]: native_row(item["user"], item["reply"]) for item in sources.values()}
        seeded = {**common, **historical}
        seed_identity = hashlib.sha256(json.dumps([GEN.hex(), sorted(seeded.items())],
            ensure_ascii=True, separators=(",", ":"), allow_nan=False).encode("ascii")).hexdigest()
        if self.restart:
            sources[2] = {"event": 5, "user": self.plan[1][1], "reply": REPLY}
        for n, layout in enumerate(LAYOUTS):
            enabled = layout != "disabled"
            observer = ModelObservation(ORIGINAL_CONVERSATION_OPENING)
            observer.set_phase("initial_process")
            receipts = []
            for i, (kind, marker) in enumerate(self.plan):
                if i == 6:
                    observer.set_phase("restart_process")
                payload = {"model": MODEL, "stream": False, "options": {"num_ctx": 8192},
                           "messages": [{"role": "system", "content": ORIGINAL_CONVERSATION_OPENING + " " + layout},
                                        {"role": "user", "content": marker}]}
                self.payloads.append(payload)
                ordinal = observer.begin(payload)
                observer.finish(ordinal, {"model": MODEL, "done": True,
                                           "message": {"role": "assistant", "content": REPLY}})
                receipt = foreground_request(payload, marker)
                receipt["scenario"] = scenario_receipt(payload["messages"], self.plan, i, sources, REPLY)
                if i >= 6:
                    receipt["phase"] = "restart_process"
                receipts.append(receipt)
            folder = self.root / "1" / (layout + "-poll" if enabled else "disabled")
            folder.mkdir(parents=True)
            model_receipt = observer.retain(folder / "model-transcript.json")
            foreground = {i + 4: native_row(marker, REPLY) for i, (_, marker) in enumerate(self.plan)}
            rows = {**seeded, **foreground}
            native = write_native(folder / "workspace", rows)
            observations = [{"marker": marker, "event": i + 4} for i, (_, marker) in enumerate(self.plan)]
            cohorts = {"initial": set(common), "initial_pending": set(), "historical": set(historical),
                       "appended": set(), "foreground": set(foreground)}
            report["execution"]["planned"].append({"trial": 1, "physical_layout": layout, "observer": "poll",
                                                    "enabled": enabled, "status": "completed", "result_index": n})
            report["results"].append({"trial": 1, "physical_layout": layout, "enabled": enabled,
                                       "drain_observer": "poll" if enabled else "none",
                                       "seeded_native_identity": seed_identity, "template_manifest_sha256": "b" * 64,
                                       "model_observation": model_receipt, "foreground_requests": receipts,
                                       "foreground_observations": observations[:6],
                                       "restart": {"foreground": {"observations": observations[6:]}} if self.restart else None,
                                       "native_conversations": native, "native_writer": {"windows": [], "rows": 0},
                                       "corpus": corpus_receipt(rows, cohorts, GEN)})
        self.report = report
        self.save_report()

    def save_report(self):
        (self.root / "workload-progress.json").write_text(json.dumps(self.report), encoding="utf-8")

    def server(self, *, foreign=False):
        captured = []
        class Handler(BaseHTTPRequestHandler):
            def send_json(self, value):
                data = json.dumps(value).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                self.send_json(TAGS if self.path == "/api/tags" else {"version": "fixture"})

            def do_POST(self):
                captured.append(json.loads(self.rfile.read(int(self.headers["Content-Length"]))))
                self.send_json({"model": "foreign" if foreign else MODEL, "done": True, "done_reason": "stop",
                                "message": {"role": "assistant", "content": "reply from test server"},
                                "prompt_eval_count": 123, "eval_count": 7, "eval_duration": 1000})

            def log_message(self, *args):
                pass
        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        def close():
            server.shutdown()
            server.server_close()
            worker.join(timeout=5)
        self.addCleanup(close)
        return server.server_port, captured

    def test_complete_exact_context_replay_and_measured_tokens(self):
        port, captured = self.server()
        result = replay(self.root, self.output, MODEL, DIGEST, port, 5)
        self.assertEqual(captured, self.payloads)
        self.assertEqual(result["completed_requests"], 4 * len(self.plan))
        self.assertEqual(result["workload_status"], "failed")  # resource failure doesn't erase contexts
        self.assertEqual(result["quality_status"], "not_assessed")
        self.assertEqual(result["status"], "recorded")
        rows = [json.loads(line) for line in (self.output / "model-replies.jsonl").read_text().splitlines()]
        self.assertEqual(len(rows), 4 * len(self.plan))
        self.assertTrue(all(row["measurements"]["tokens_measured"] for row in rows))
        self.assertEqual(rows[0]["measurements"]["prompt_eval_count"], 123)
        self.assertIsNone(rows[0]["measurements"]["load_duration"])

    def test_refuses_modified_transcript_and_context_receipt(self):
        transcript = self.root / "1" / "disabled" / "model-transcript.json"
        trial = self.report["results"][0]
        trial["foreground_requests"][0]["context_sha256"] = "f" * 64
        with self.assertRaisesRegex(ValueError, "receipt differs"):
            select_requests(transcript, trial)
        transcript.write_bytes(transcript.read_bytes() + b" ")
        with self.assertRaisesRegex(ValueError, "digest differs"):
            select_requests(transcript, trial)

    def test_foreground_replay_reclassifies_request_and_preserves_historical_format(self):
        transcript = self.root / "1" / "disabled" / "model-transcript.json"
        trial = self.report["results"][0]
        original = transcript.read_bytes()
        data = json.loads(original)
        for timed in (False, True):
            legacy = deepcopy(data)
            if not timed:
                for row in legacy["records"]:
                    del row["request_elapsed_ns"]
            payload = canonical_bytes(legacy)
            transcript.write_bytes(payload)
            receipt = deepcopy(trial["model_observation"])
            receipt.pop("reasoning_offers")
            receipt["sha256"] = hashlib.sha256(payload).hexdigest()
            restored = dict(trial, model_observation=receipt)
            self.assertEqual(len(select_requests(transcript, restored)), len(self.plan))
        # A self-consistent receipt can still contain a falsified stage.
        # The former replay path trusted the supplied stage labels.
        forged = deepcopy(data)
        request = forged["records"][0]["request"]
        request["messages"][0]["content"] = "internal associative-memory retrieval planner"
        payload = canonical_bytes(forged)
        transcript.write_bytes(payload)
        changed = deepcopy(trial)
        changed["model_observation"] = transcript_receipt(transcript, forged["records"], payload)
        expected = changed["foreground_requests"][0]
        expected.update(foreground_request(request, expected["marker"]))
        expected["scenario"]["actual_messages"] = request["messages"]
        with self.assertRaisesRegex(ValueError, "request identity or order"):
            select_requests(transcript, changed)
        # Cognitive metadata is not a quality rating, but when supplied it
        # must describe the same actual transcript.
        transcript.write_bytes(original)
        receipt = deepcopy(trial["model_observation"])
        receipt["reasoning_offers"]["summary"]["requests"] = 1
        with self.assertRaisesRegex(ValueError, "measurement receipt differs"):
            select_requests(transcript, dict(trial, model_observation=receipt))

    def test_refuses_reordered_or_undeclared_foreground_transport(self):
        transcript = self.root / "1" / "disabled" / "model-transcript.json"
        trial = self.report["results"][0]
        original = json.loads(transcript.read_bytes())
        for fault in ("reordered", "extra"):
            with self.subTest(fault=fault):
                data = deepcopy(original)
                records = data["records"]
                if fault == "reordered":
                    records[0]["request"], records[1]["request"] = (
                        records[1]["request"], records[0]["request"])
                else:
                    extra = deepcopy(records[0])
                    extra["request"]["messages"][-1]["content"] = "Unexpected extra foreground exchange."
                    records.insert(1, extra)
                    for ordinal, record in enumerate(records):
                        record["ordinal"] = ordinal
                payload = canonical_bytes(data)
                transcript.write_bytes(payload)
                changed = dict(trial, model_observation=transcript_receipt(
                    transcript, records, payload))
                with self.assertRaisesRegex(ValueError, "foreground transport inventory or order differs"):
                    select_requests(transcript, changed)

    def test_refuses_modified_derived_scenario_context(self):
        transcript = self.root / "1" / "disabled" / "model-transcript.json"
        trial = deepcopy(self.report["results"][0])
        scenario = trial["foreground_requests"][3]["scenario"]
        self.assertFalse(scenario["checks"]["source_0_text_pair"])
        scenario["checks"]["source_0_text_pair"] = True
        scenario["passed"] = True
        with self.assertRaisesRegex(ValueError, "derived context evidence differs"):
            select_requests(transcript, trial)
        trial = deepcopy(self.report["results"][0])
        trial["foreground_requests"][3]["scenario"]["native_sources"][0]["user"] = "different source"
        with self.assertRaisesRegex(ValueError, "native source identity differs"):
            select_requests(transcript, trial)

    def test_refuses_native_source_substitution_and_changed_owner(self):
        trial = self.report["results"][0]
        original = deepcopy(trial)
        trial["foreground_requests"][3]["scenario"]["native_sources"][0]["event"] = 1
        self.save_report()
        with self.assertRaisesRegex(ValueError, "retained native scenario source identity differs"):
            load_matrix(self.root)
        self.report["results"][0] = original
        self.save_report()
        path = self.root / "1/disabled/workspace/R2/r2_memory.db"
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("UPDATE r2_log_conversations SET assistant_text='changed' WHERE event_id=2")
        with self.assertRaisesRegex(ValueError, "retained native archive receipt differs"):
            load_matrix(self.root)

    def test_refuses_incomplete_or_mismatched_matrix(self):
        self.report["results"][1]["seeded_native_identity"] = "d" * 64
        self.save_report()
        with self.assertRaisesRegex(ValueError, "identity differs"):
            load_matrix(self.root)
        self.report["results"].pop()
        self.save_report()
        with self.assertRaisesRegex(ValueError, "incomplete"):
            load_matrix(self.root)

    def test_wrong_model_or_missing_measurements_never_invented(self):
        with self.assertRaisesRegex(ValueError, "tag/digest"):
            model_identity(TAGS, MODEL, "f" * 64)
        response = {"model": MODEL, "done": True, "message": {"role": "assistant", "content": "x"}}
        self.assertFalse(response_measurement(response, MODEL)["tokens_measured"])
        self.assertIsNone(response_measurement(response, MODEL)["eval_count"])
        response["eval_count"] = True
        with self.assertRaisesRegex(ValueError, "measurement"):
            response_measurement(response, MODEL)

    def test_failed_reply_retained_with_actual_inflight_identity(self):
        port, captured = self.server(foreign=True)
        with self.assertRaisesRegex(ValueError, "foreign model"):
            replay(self.root, self.output, MODEL, DIGEST, port, 5)
        self.assertEqual(captured, self.payloads[:1])
        report = json.loads((self.output / "replay-summary.json").read_text())
        self.assertEqual(report["status"], "failed")
        self.assertEqual(report["completed_requests"], 0)
        self.assertEqual(report["in_flight"]["marker"], self.plan[0][1])
        row = json.loads((self.output / "model-replies.jsonl").read_text())
        self.assertEqual(row["response"]["model"], "foreign")
        self.assertIn("measurement_error", row)


class RestartReplayTests(ReplayTests):
    restart = True

    def test_refuses_wrong_restart_phase(self):
        self.report["results"][0]["foreground_requests"][-1]["phase"] = "initial_process"
        self.save_report()
        with self.assertRaisesRegex(ValueError, "phase differs"):
            load_matrix(self.root)

    def test_refuses_shifted_native_restart_observation_boundary(self):
        trial = self.report["results"][0]
        initial = trial["foreground_observations"]
        restarted = trial["restart"]["foreground"]["observations"]
        # Preserve the concatenation, order, native rows, request phase
        # and all final digests. Only the claimed process boundary moves.
        initial.append(restarted.pop(0))
        self.save_report()
        with self.assertRaisesRegex(ValueError, "observation phase differs"):
            load_matrix(self.root)
        restarted.insert(0, initial.pop())
        restarted.insert(0, initial.pop())
        self.save_report()
        with self.assertRaisesRegex(ValueError, "observation phase differs"):
            load_matrix(self.root)

    def test_refuses_missing_restart_configuration(self):
        self.report["configuration"]["restart_before_drain"] = False
        self.save_report()
        with self.assertRaisesRegex(ValueError, "requires a restarted process"):
            load_matrix(self.root)


class CrossRevisionReplayTests(unittest.TestCase):
    restart = True
    save_report = ReplayTests.save_report
    server = ReplayTests.server

    def setUp(self):
        # Reuse the real retained-transcript and loopback fixture, then
        # construct two distinct source roles from its controlled payloads.
        ReplayTests.setUp(self)
        prior = self.report
        original = self.payloads
        self.payloads = []
        self.report = {k: v for k, v in prior.items() if k not in ("execution", "results")}
        self.report["revisions"] = {"baseline": BASELINE, "candidate": "b"*40}
        self.report["planned"] = cross_revision_plan(1, "poll")
        self.report["results"] = []
        for entry in self.report["planned"]:
            source, layout, mode = (entry[k] for k in ("source", "physical_layout", "observer"))
            index = LAYOUTS.index(layout)
            trial = deepcopy(prior["results"][index])
            old = self.root / "1" / (layout + "-poll" if entry["enabled"] else "disabled")
            new = self.root / "1" / source / (layout + "-" + mode)
            new.mkdir(parents=True)
            shutil.copyfile(old / "model-transcript.json", new / "model-transcript.json")
            shutil.copytree(old / "workspace", new / "workspace")
            binary = new / "r2-offline-conversation"
            binary.write_bytes((source + "/" + layout).encode("ascii"))
            digest = hashlib.sha256(binary.read_bytes()).hexdigest()
            entry.update(status="completed", result_index=len(self.report["results"]), binary_sha256=digest)
            trial.update(source=source, source_revision=self.report["revisions"][source],
                         common_source_preserved=True, binary_sha256=digest)
            self.report["results"].append(trial)
            self.payloads.extend(original[index*len(self.plan):(index+1)*len(self.plan)])
        self.save_report()

    def test_cross_revision_replay_and_review_keep_source_roles_separate(self):
        port, captured = self.server()
        summary = replay(self.root, self.output, MODEL, DIGEST, port, 5)
        self.assertEqual(captured, self.payloads)
        self.assertEqual(summary["completed_requests"], 6 * len(self.plan))
        self.assertEqual(summary["revisions"], self.report["revisions"])
        packet = prepare(self.root, self.output)
        self.assertEqual(len(packet["records"]), 6 * len(self.plan))
        reviewed = deepcopy(packet)
        for item in reviewed["records"]:
            evidence = item["evidence"]
            baseline = evidence["source"] == "baseline"
            self.assertEqual(evidence["source_revision"], self.report["revisions"][evidence["source"]])
            for axis in item["ratings"]:
                item["ratings"][axis] = "fail" if baseline else "pass"
            if baseline:
                item["notes"] = "Controlled reviewer failure, not measured model quality."
        review = summarize_review(packet, reviewed)
        groups = review["by_source_layout_observer"]
        self.assertEqual(groups["baseline"]["three-file"]["poll"]["task"]["pass_fraction_assessed"], 0)
        self.assertEqual(groups["candidate"]["three-file"]["poll"]["task"]["pass_fraction_assessed"], 1)
        self.assertNotIn("by_layout", review)
        self.assertFalse(review["topology_authorized"])
        reviewed["records"][0]["evidence"]["source_revision"] = "c"*40
        with self.assertRaises(ValueError):
            summarize_review(packet, reviewed)

    def test_cross_revision_source_or_retained_binary_cannot_be_substituted(self):
        original = deepcopy(self.report)
        for change in (
            lambda report: report["results"][0].update(source_revision="c"*40),
            lambda report: report["planned"][0].update(source="candidate"),
            lambda report: report["revisions"].update(baseline="c"*40),
        ):
            self.report = deepcopy(original)
            change(self.report)
            self.save_report()
            with self.assertRaises(ValueError):
                load_matrix(self.root)
        self.report = original
        self.save_report()
        binary = self.root / "1/baseline/disabled-poll/r2-offline-conversation"
        binary.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "binary digest differs"):
            load_matrix(self.root)


if __name__ == "__main__":
    unittest.main()
