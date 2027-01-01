"""Resume only the unacknowledged foreground cohort from the exact stopped archive."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
from types import SimpleNamespace
import zipfile

from authentic_boundary import digest, encode, inventory
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_drain_observation import observe_live_drain
from r2_cognitive_layout_fixture import activate_environment, layout_flags, projection_receipt
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import progress, stop_trial
from r2_cognitive_model_observation import ModelObservation
from verify_refresh_archive import extract, projection_suffix
import r2_offline_conversation_integration as fixture


if __name__ == "__main__":
    raw, source, root = (Path(arg).resolve() for arg in sys.argv[1:])
    assert digest(raw) == "3df26b58e9f7687394f62931c7709eff24df785ca0a6b754ca06865aebd0bcc1"
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        original = extract(archive, "workspace/", root / "donor")
        earlier = json.loads(archive.read("downstream-readback.json"))
    observed = earlier["disputed_followup"]["event"]
    feedback = earlier["recall"]["event"]
    assert (feedback, observed) == (4315, 4316)
    flags = layout_flags("four-file")
    cohorts = {"followup": {observed}, "earlier_foreground": {feedback}}
    initial = progress(original, cohorts, **flags, trace_cohorts=("followup",))
    assert not earlier["drain"]["complete_at_last_sample_within_deadline"]
    assert any(entry["remaining"] for entry in initial["cohorts"].values())
    projection = projection_receipt(original, require_current=True, verify_current_rows=True)
    assert projection["head"] == 19773
    hashes = inventory(original)
    corpus = native_snapshot(original)
    out = root / "evidence"
    binary = fixture.compile_core(out, source_root=source, accelerate_reflection=False,
                                  prepared_layout=True, accelerate_cognitive_model=True)
    work = out / "workspace"
    shutil.copytree(original, work, dirs_exist_ok=True)
    assert inventory(work) == hashes
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    server, thread = fixture.serve()
    try:
        env = fixture.runtime_environment(work, f"http://127.0.0.1:{server.server_port}", 8192)
        activate_environment(env, "four-file")
        log = out / "native.log"
        with model_controls(SimpleNamespace(feedback_revision=True)), log.open("w") as output:
            fixture.LocalOllama.request_observer = observer
            child = subprocess.Popen([str(binary)], cwd=work, env=env, stdin=subprocess.PIPE,
                                     stdout=output, stderr=subprocess.STDOUT, text=True)
            try:
                drain = observe_live_drain(90,
                    lambda: (progress(work, cohorts, **flags, trace_cohorts=("followup",)), {}),
                    lambda: child.poll() is None, interval_seconds=.5)
                (out / "reopened-live-drain.json").write_text(encode(drain) + "\n")
            finally:
                if child.poll() is None:
                    try:
                        stop_trial(child)
                    finally:
                        if child.poll() is None:
                            child.kill()
                            child.wait()
                child.stdin.close()
    finally:
        fixture.LocalOllama.request_observer = None
        observer.retain(out / "model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
    assert inventory(original) == hashes and native_snapshot(work) == corpus
    after = projection_receipt(work, verify_current_rows=True)
    result = dict(initial=initial, after=progress(work, cohorts, **flags, trace_cohorts=("followup",)),
                  verified_projection=after, suffix=projection_suffix(work, projection, after),
                  new_model_requests=len(observer.records), returncode=child.returncode, binary_sha256=digest(binary),
                  completed_live=drain["complete_at_last_sample_within_deadline"])
    (out / "reopened-followup-readback.json").write_text(encode(result)+"\n")
    print(encode(result), flush=True)
    assert child.returncode == 0 and not any(marker in log.read_text(errors="replace")
                                         for marker in ("ERROR: AddressSanitizer", "runtime error:", "LeakSanitizer"))
