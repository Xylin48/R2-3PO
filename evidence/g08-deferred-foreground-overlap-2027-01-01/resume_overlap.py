"""Cold continuation from the clean arm's exact pending projection and 18 assessments."""
from contextlib import closing
import json
from pathlib import Path
import shutil
import subprocess
import sys
import time
from types import SimpleNamespace
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode, inventory
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_compatibility_common import projection_ro
from r2_cognitive_host_review import deferred_restart_choice, verified_choices
from r2_cognitive_layout_fixture import activate_environment, load_manifest, read_group_tx
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation
from r2_cognitive_prepared_cut_verification import RECEIPT
from summarize_refresh import payloads, read_events
from verify_refresh_archive import extract, projection_suffix
import r2_offline_conversation_integration as fixture


def write(path, value):
    path.write_text(encode(value)+"\n")


def run(raw, source, root):
    assert digest(raw) == "300c2018441d32a6916e6904f6971c3b97b939e9d9c256fb3b614746a5915ada"
    with zipfile.ZipFile(raw) as z:
        assert z.testzip() is None
        first = extract(z,"evidence/common-deferral/workspace/",root/"input")
        original = extract(z,"evidence/original/workspace/",root/"input")
    first_state = boundary(first)
    before = boundary(original)
    assert before["counts"] == [(2,18)] and before["checkpoint"] == [(1,20)]
    projection = before["projection"]
    assert (projection["acknowledged"],projection["applied"],projection["head"]) == (2983,2983,2984)
    split = original/"cognitive-prepared"
    manifest = load_manifest(split)
    with closing(projection_ro(split/"episodic.db")) as db:
        db.execute("BEGIN")
        group = read_group_tx(db,manifest.binding,2983)
        assert (group.first,group.last) == (2984,2984)
    initial_suffix = projection_suffix(original,first_state["projection"],projection)
    assert initial_suffix["unprojected_groups"] == 1
    pin = inventory(original)
    corpus = native_snapshot(original)
    assert len(corpus[0]) == 4230
    out = root/"evidence"
    binary = fixture.compile_core(out,source_root=source,accelerate_reflection=False,prepared_layout=True,
                                  accelerate_cognitive_model=True)
    work = out/"workspace"
    shutil.copytree(original,work,dirs_exist_ok=True)
    assert inventory(work) == pin
    with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
        (candidate,), = db.execute(
            "SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    server,thread = fixture.serve()
    endpoint = "100-second-observation"
    log = out/"native.log"
    try:
        env = fixture.runtime_environment(work,f"http://127.0.0.1:{server.server_port}",8192)
        activate_environment(env,"four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)), log.open("w") as stream, (
                out/"observations.jsonl").open("w",buffering=1) as samples:
            fixture.LocalOllama.request_observer = observer
            fixture.LocalOllama.compatibility_reasoning = lambda payload: deferred_restart_choice(
                payload,candidate,18,before_restart=False)
            started = time.monotonic_ns()
            child = subprocess.Popen([str(binary)],cwd=work,env=env,stdin=subprocess.PIPE,
                                     stdout=stream,stderr=subprocess.STDOUT,text=True)
            try:
                while time.monotonic_ns()-started < 100*10**9 and child.poll() is None:
                    with closing(db_ro(work/"cognitive-prepared/episodic.db")) as src:
                        (ack,), = src.execute("SELECT after_id FROM r2_ci_projection_group_ack_v1 WHERE id=1").fetchall()
                    with closing(db_ro(work/"cognitive-workspace.db")) as db:
                        (count,), = db.execute("SELECT count(*) FROM ci_extended_assessment").fetchall()
                    samples.write(json.dumps(dict(elapsed_ns=time.monotonic_ns()-started,ack=ack,count=count))+"\n")
                    if ack>=2984 and count>=20:
                        endpoint = "original-group-ack-and-two-review-receipts"
                        break
                    time.sleep(.25)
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
        observer.retain(out/"model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)

    assert child.returncode == 0 and native_snapshot(work) == corpus and inventory(original) == pin
    after = boundary(work)
    with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
        received = db.execute(f"SELECT digest FROM {RECEIPT} WHERE first=2984 AND last=2984").fetchall()
    assert received==( [(group.digest,)] if after["projection"]["applied"]>=2984 else [])
    assert not after["decisions"] and after["counts"][0][1]>=18
    trace = read_events(log)
    phases = payloads(log.read_text(errors="replace").splitlines(),"G08_WAIT")
    report = dict(endpoint=endpoint,exit=child.returncode,before=before,after=after,
                  pending_group_sha256=group.digest,original_group_target_receipts=received,
                  before_suffix=initial_suffix,after_suffix=projection_suffix(work,first_state["projection"],after["projection"]),
                  source_advances=trace["advances"],earned=trace["earned"],wait_count=len(phases),
                  requested_wait_ms=sum(int(r[2]) for r in phases),actual_wait_ns=sum(int(r[1])-int(r[0]) for r in phases),
                  actual_model_stages=[r["stage"] for r in observer.records],
                  matched_original_oracle_responses=len(list(verified_choices(observer.records,candidate,18,defer=True))))
    write(out/"cold-restart-readback.json",report)
    print(encode(report),flush=True)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
