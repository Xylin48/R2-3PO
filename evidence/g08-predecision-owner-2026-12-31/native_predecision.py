"""Contained native replay from the authenticated full-review verifier suffix."""
from collections import Counter
from contextlib import closing
import io
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tarfile
import time
from types import SimpleNamespace
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode, inspect, inventory
import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import review_choice
from r2_cognitive_layout_fixture import activate_environment
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation

BOUND_S = 45

def capture(root, work, source, base, *, entry_verified=63, entry_head=9334):
    trial = root/"evidence"/"native"
    trial.mkdir()
    before = boundary(work)
    assert before["verify"] == [(entry_verified,0)] and not before["decisions"]
    assert before["projection"]["head"] == entry_head and before["projection"]["current_rows_verified"]
    native_before = native_snapshot(work)
    assert len(native_before[0]) == 4230
    pin = inventory(work)
    binary = fixture.compile_core(trial,source_root=source,accelerate_reflection=False,
                                  prepared_layout=True,accelerate_cognitive_model=True)
    workspace = trial/"workspace"
    shutil.copytree(work,workspace,dirs_exist_ok=True)
    assert inventory(workspace) == pin
    with closing(db_ro(workspace/"cognitive-workspace.db")) as db:
        (candidate,), = db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
    fixture.LocalOllama.compatibility_reasoning = lambda payload: review_choice(payload,candidate,base)
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    fixture.LocalOllama.request_observer = observer
    server,thread = fixture.serve()
    log = trial/"native.log"
    end_reason = "deadline"
    try:
        env = fixture.runtime_environment(workspace,f"http://127.0.0.1:{server.server_port}",8192)
        activate_environment(env,"four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)), log.open("w") as stream, (
                trial/"samples.jsonl").open("w",buffering=1) as samples:
            start = time.monotonic_ns()
            child = subprocess.Popen([str(binary)],cwd=workspace,env=env,stdin=subprocess.PIPE,
                                     stdout=stream,stderr=subprocess.STDOUT,text=True)
            try:
                while time.monotonic_ns()-start < BOUND_S*10**9 and child.poll() is None:
                    try:
                        uri = (workspace/"cognitive-workspace.db").as_uri()+"?mode=ro"
                        with closing(sqlite3.connect(uri,uri=True,timeout=.2)) as db:
                            row = db.execute("SELECT position,verified FROM ci_extended_verify_v1").fetchone()
                            t = time.monotonic_ns()-start
                            samples.write(json.dumps([t,row])+"\n")
                            if row == (80,1):
                                end_reason = "verified-workspace-visible"
                                break
                    except sqlite3.OperationalError as error:
                        if "locked" not in str(error).lower() and "busy" not in str(error).lower():
                            raise
                    time.sleep(.20)
            finally:
                if child.poll() is None:
                    try:
                        stop_trial(child)
                    finally:
                        if child.poll() is None:
                            child.kill()
                            child.wait()
                child.stdin.close()
                (trial/"stop.json").write_text(encode(dict(status=child.returncode,endpoint=end_reason,
                                                          elapsed_ns=time.monotonic_ns()-start))+"\n")
    finally:
        fixture.LocalOllama.compatibility_reasoning = None
        fixture.LocalOllama.request_observer = None
        observer.retain(trial/"model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
        assert not thread.is_alive()
    after = boundary(workspace)
    assert native_snapshot(workspace) == native_before and inventory(work) == pin
    raw = log.read_text(errors="replace")
    lines = raw.splitlines()
    scopes = [line[line.index("G08_OWNER "):] for line in lines if "G08_OWNER " in line]
    roots = [line.split() for line in scopes if line.split()[2] == "0"]
    slices = [list(map(int,line.split()[-5:])) for line in lines if "G08_SLICE " in line]
    receipts = [line for line in lines if "[R2 Prepared Scheduler]" in line or "preparation_progress=" in line]
    gate = Counter()
    for line in lines:
        for marker in ("G08_REASON_GATE ","G08_REASON_PROJECTION ","G08_REASON_BUILD "):
            if marker in line:
                gate[line[line.index(marker):]] += 1
    saved = dict(reason_gate_counts=gate,before=before,after=after,end_reason=end_reason,exit_status=child.returncode,
                 thread_cpu_ns=sum(int(r[8]) for r in roots),owner_elapsed_ns=sum(int(r[7]) for r in roots),
                 owner_visits=len(roots), slices=len(slices), slice_ms=sum(r[1] for r in slices),
                 requested_pause_ms=sum(r[2] for r in slices), admitted=sum(r[4]-r[3] for r in slices),
                 host_metric_lines=receipts,requests=len(observer.records), binary_sha256=digest(binary))
    (trial/"result.json").write_text(encode(saved)+"\n")
    print(encode(saved),flush=True)
    assert child.returncode == 0
    assert not any(x in raw for x in ("ERROR: AddressSanitizer","runtime error:","LeakSanitizer"))
    assert after["synthesis"] == before["synthesis"]
    assert after["verify"][0][0] >= entry_verified

def read_native_base(archive):
    with zipfile.ZipFile(archive) as outer, tarfile.open(
            fileobj=io.BytesIO(outer.read("matched.tar.xz"))) as inner:
        base = json.load(inner.extractfile("matched/run/common-6/common.json"))["bootstrap"]["native_base"]
    return base

if __name__ == "__main__":
    root, archive, source = (Path(p).resolve() for p in sys.argv[1:])
    work, state = inspect(root/"input",archive,"full",
        "5f5c5f83ed9c03a71eb74b7926763199192b9e4be9d53f08f5ca71702174f769")
    assert state["inner_sha256"] == "6f5de260c1e0f0e782e1df116fb5bbbf0195d7b2e8b139105f95d989344bfb87"
    base = read_native_base(archive)
    capture(root,work,source,base)
