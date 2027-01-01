"""Exercise original feedback and disputed recall on an authenticated delivered cut."""
from contextlib import closing
import json
from pathlib import Path
import shutil
import subprocess
import sys
import time
from types import SimpleNamespace
import zipfile

from authentic_boundary import db_ro, digest, encode, inventory
from r2_cognitive_compatibility import await_condition, durable_history, native_snapshot, preserve_history
from r2_cognitive_drain_observation import observe_live_drain
from r2_cognitive_layout_fixture import activate_environment, layout_flags, projection_quiet, projection_receipt
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_extended import (
    APPLIED, CROWDED_FEEDBACK_QUERY, DISPUTED_QUERY, OBSOLETE, extended_status,
    feedback_choice_from_native, feedback_delivery, verify_feedback_model_input, verify_foreground_recall,
)
from r2_cognitive_mixed_workload import progress, stop_trial
from r2_cognitive_model_observation import ModelObservation
import r2_offline_conversation_integration as fixture


def save(path, value):
    path.write_text(encode(value) + "\n")


def restore(raw, reconciliation, root):
    assert digest(raw) == "4d60015e0f92a588f47b6b3435835dfa3ae230dbea5094f877c1fc96a512cc56"
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        members = [name for name in archive.namelist() if name.startswith("control/workspace/")]
        assert members and all(".." not in Path(name).parts for name in members)
        archive.extractall(root, members)
    work = root / "control/workspace"
    before = json.loads(reconciliation.read_text())["control"]["native"]
    assert projection_receipt(work, require_current=True, verify_current_rows=True) == before["projection"]
    assert before["boundary"]["state"] == 2 and before["boundary"]["verification"] == [80, 1]
    assert extended_status(work, "four-file") == (2, 1, 53)
    with closing(db_ro(work / "cognitive-prepared/knowledge.db")) as db:
        (result, candidate, operation, seal), = db.execute("SELECT id,candidate,operation,seal FROM ci_extended_result_v1").fetchall()
        (proof,), = db.execute("SELECT proof FROM ci_extended_delivery_proof_v1").fetchall()
    assert before["publication"][0][4] == operation.hex() == "b6ffd60d0dae8d4164f6cd93f8897db1cea27a1105b0ca307aec1467b9f5f884"
    assert before["publication"][0][3] == seal.hex() and before["proof"][0][3] == proof.hex()
    return work, result, candidate


if __name__ == "__main__":
    raw, reconciliation, source, scratch, evidence = (Path(arg).resolve() for arg in sys.argv[1:])
    original, adoption, candidate = restore(raw, reconciliation, scratch)
    original_pin = inventory(original)
    original_rows, generation = native_snapshot(original)
    assert len(original_rows) == 4230
    binary = fixture.compile_core(evidence, source_root=source, accelerate_reflection=False,
                                  prepared_layout=True, accelerate_cognitive_model=True)
    work = evidence / "workspace"
    shutil.copytree(original, work, dirs_exist_ok=True)
    assert inventory(work) == original_pin
    flags = layout_flags("four-file")
    accepted = durable_history(work, **flags)
    server, server_thread = fixture.serve()
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    log = evidence / "native.log"
    status = {"bin_sha256": digest(binary), "input_inventory": original_pin,
              "bounds_s": {"startup_or_foreground_visible_each": 45, "feedback": 120, "drain": 45, "projection": 30}}
    try:
        env = fixture.runtime_environment(work, f"http://127.0.0.1:{server.server_port}", 8192)
        activate_environment(env, "four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)), log.open("w") as output:
            fixture.LocalOllama.request_observer = observer
            started = time.monotonic_ns()
            child = subprocess.Popen([str(binary)], cwd=work, env=env, stdin=subprocess.PIPE,
                                     stdout=output, stderr=subprocess.STDOUT, text=True)
            try:
                await_condition(child, log, lambda: "R2-3PO ONLINE" in log.read_text(errors="replace"))
                query = CROWDED_FEEDBACK_QUERY
                with fixture.LocalOllama.lock:
                    feedback_start = len(fixture.LocalOllama.requests)
                    fixture.LocalOllama.compatibility_reasoning = lambda payload: feedback_choice_from_native(
                        payload, work, generation, candidate, query, fixture.REPLY)
                recall = verify_foreground_recall(child, log, work, APPLIED, True, query=query, layout="four-file")
                assert (recall["result"], recall["candidate"]) == (adoption, candidate)
                assert recall["event"] not in original_rows
                status["recall"] = recall
                observed = {}
                def revised():
                    row = feedback_delivery(work, generation, candidate, recall["event"], query, layout="four-file")
                    if row is not None:
                        observed.update(row)
                    return bool(observed)
                await_condition(child, log, revised, timeout=120, poll_interval=.5)
                status["feedback"] = observed
                with fixture.LocalOllama.lock:
                    requests = list(fixture.LocalOllama.requests[feedback_start:])
                    fixture.LocalOllama.compatibility_reasoning = None
                assert f"Relation feedback offer={observed['offer']} endpoint={observed['anchor']} turn={recall['event']}." in log.read_text(errors="replace")
                verify_feedback_model_input(requests, observed, candidate, query, original_rows[observed["anchor"]][-2])
                status["feedback_model_input_verified"] = True
                followup = verify_foreground_recall(child, log, work, OBSOLETE, query=DISPUTED_QUERY,
                                                   disputed_receipt=recall, layout="four-file")
                assert followup["event"] != recall["event"] and followup["event"] not in original_rows
                status["disputed_followup"] = followup
                cohort = {"followup": {followup["event"]}, "earlier_foreground": {recall["event"]}}
                drain = observe_live_drain(45,
                    lambda: (progress(work, cohort, **flags, trace_cohorts=("followup",)), {}),
                    lambda: child.poll() is None, interval_seconds=.5)
                status["drain"] = drain
                assert not drain["process_exited"] and drain["complete_at_last_sample_within_deadline"]
                assert drain["event_stages"][followup["event"]]["last_stages"]["acknowledged"]
                await_condition(child, log, lambda: projection_quiet(work), timeout=30, poll_interval=.5)
                preserve_history(accepted, durable_history(work, **flags), "recovered-deferred-feedback")
            finally:
                if child.poll() is None:
                    try:
                        stop_trial(child)
                    finally:
                        if child.poll() is None:
                            child.kill()
                            child.wait()
                child.stdin.close()
                status.update(exit=child.returncode, elapsed_ns=time.monotonic_ns()-started)
    finally:
        fixture.LocalOllama.request_observer = None
        observer.retain(evidence / "model-transcript.json")
        server.shutdown()
        server.server_close()
        server_thread.join(5)
        rows, final_generation = native_snapshot(work)
        assert final_generation == generation and all(rows.get(key) == row for key, row in original_rows.items())
        status["new_native_rows"] = [list(rows[key]) for key in sorted(set(rows)-set(original_rows))]
        status["projection"] = projection_receipt(work, verify_current_rows=True)
        status["candidate_status"] = extended_status(work, "four-file")
        status["input_preserved"] = inventory(original) == original_pin
        save(evidence / "downstream-readback.json", status)
        print(encode({k: v for k, v in status.items() if k not in ("input_inventory", "drain")}), flush=True)
    assert status["exit"] == 0 and status["input_preserved"]
    assert status["projection"]["current_rows_verified"] and len(status["new_native_rows"]) == 2
    assert not any(flag in log.read_text(errors="replace") for flag in ("ERROR: AddressSanitizer", "LeakSanitizer", "runtime error:"))
