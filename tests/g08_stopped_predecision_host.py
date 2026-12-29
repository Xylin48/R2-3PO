"""Measure real original-host predecision pacing on a detached archive."""
from contextlib import closing
import hashlib
import io
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess
import sys
import tarfile
import time
from types import SimpleNamespace
import zipfile

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import await_condition,native_snapshot
from r2_cognitive_host_review import review_choice,deferred_restart_choice,verified_choices
from r2_cognitive_layout_fixture import activate_environment,layout_flags
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation

def digest(b):
    return hashlib.sha256(b).hexdigest()

def state(workspace,layout,case):
    path=workspace/("cognitive-single/roles.db" if layout=="one-file" else "cognitive-workspace.db")
    prefix="r2w_" if layout=="one-file" else ""
    with closing(sqlite3.connect(path.as_uri()+"?mode=ro",uri=True,timeout=.5)) as db:
        db.execute("BEGIN")
        rows=db.execute("SELECT visited,assessed,through_count FROM ci_extended_audit_cursor WHERE thread=1").fetchall()
        cursor=rows[0] if rows else (0,0,0)
        pos, sealed=db.execute(f"SELECT coalesce(max(position),0),coalesce(max(seal IS NOT NULL),0) FROM {prefix}ci_extended_manifest_v1").fetchone()
        verified,=db.execute(f"SELECT coalesce(max(position),0) FROM {prefix}ci_extended_verify_v1").fetchone()
        counts={t:db.execute(f"SELECT count(*) FROM {t}").fetchone()[0] for t in
            ("ci_extended_assessment","ci_extended_synthesis","ci_extended_decision_v1","ci_concept_reasoning")}
        marker={"audit":cursor[0],"build":pos,"verify":verified}[case]
    return {"cursor":cursor,"position":pos,"sealed":sealed,"verified":verified,"counts":counts,"marker":marker}

def main():
    scenario, layout, case, digest_expected, donor, candidate, archive_path, output = sys.argv[1:]
    archive_path, output=map(Path,(archive_path,output))
    assert fixture.REPO.resolve()==Path(os.environ["G08_EXPECT_SOURCE_ROOT"]).resolve()
    output.mkdir(parents=True,exist_ok=True)
    binary=fixture.compile_core(output,accelerate_reflection=False,accelerate_cognitive_model=True,**layout_flags(layout))
    raw=archive_path.read_bytes()
    assert digest(raw)==digest_expected
    prefix=f"matched/run/{scenario}-review/{layout}/workspace/"
    workspace=output/"workspace"
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        assert z.testzip() is None and z.namelist()==["matched.tar.xz"]
        inner=z.read("matched.tar.xz")
    with tarfile.open(fileobj=io.BytesIO(inner)) as tar:
        assert tar.extractfile("revision").read().decode().strip()==donor
        assert tar.extractfile("exit-status").read().strip()==b"1"
        native_base=json.load(tar.extractfile("matched/run/common-6/common.json"))["bootstrap"]["native_base"]
        for m in tar.getmembers():
            if not m.name.startswith(prefix):
                continue
            rel=Path(m.name[len(prefix):])
            assert not rel.is_absolute() and ".." not in rel.parts
            if m.isdir():
                (workspace/rel).mkdir(parents=True,exist_ok=True)
            elif m.isfile():
                p=workspace/rel
                p.parent.mkdir(parents=True,exist_ok=True)
                p.write_bytes(tar.extractfile(m).read())
            else:
                raise AssertionError(m.name)
    for journal in workspace.rglob("*.db-journal"):
        with closing(sqlite3.connect(journal.with_name(journal.name[:-8]))) as db:
            assert db.execute("PRAGMA quick_check").fetchall()==[("ok",)]
    initial_native=native_snapshot(workspace)
    assert len(initial_native[0])==4230
    initial=state(workspace,layout,case)
    assert initial["marker"]=={"audit":32,"build":47,"verify":7}[case]
    assert initial["counts"]["ci_extended_decision_v1"]==0
    owner=workspace/("cognitive-single/roles.db" if layout=="one-file" else "cognitive-workspace.db")
    with closing(sqlite3.connect(owner)) as db:
        ((concept,),)=db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
    observer=ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    server,thread=fixture.serve()
    log=output/"continued.log"
    try:
        env=fixture.runtime_environment(workspace,f"http://127.0.0.1:{server.server_port}",8192)
        activate_environment(env,layout)
        env["R2_COGNITIVE_SCHEDULER_TRACE"]="1"
        with model_controls(SimpleNamespace(feedback_revision=True)):
            with fixture.LocalOllama.lock:
                fixture.LocalOllama.request_observer=observer
                fixture.LocalOllama.compatibility_reasoning=(
                    (lambda payload: deferred_restart_choice(payload,concept,native_base,before_restart=False))
                    if scenario=="deferred" else
                    (lambda payload: review_choice(payload,concept,native_base,defer=False)))
            with log.open("w") as f:
                child=subprocess.Popen([str(binary)],cwd=workspace,env=env,stdin=subprocess.PIPE,
                    stdout=f,stderr=subprocess.STDOUT,text=True)
                start=time.monotonic()
                try:
                    await_condition(child,log,lambda:"R2-3PO ONLINE" in log.read_text(errors="replace"))
                    while child.poll() is None and time.monotonic()-start<300:
                        try:
                            current=state(workspace,layout,case)
                        except sqlite3.OperationalError as e:
                            if "locked" not in str(e).lower():
                                raise
                        else:
                            if current["marker"]>=initial["marker"]+16:
                                break
                        time.sleep(.2)
                finally:
                    if child.poll() is None:
                        stop_trial(child)
                    if child.stdin is not None:
                        child.stdin.close()
                assert child.returncode==0
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.request_observer=None
            fixture.LocalOllama.compatibility_reasoning=None
        observer.retain(output/"model-transcript.json")
        server.shutdown();server.server_close();thread.join(5)
        assert not thread.is_alive()
    final=state(workspace,layout,case)
    assert native_snapshot(workspace)==initial_native
    assert initial["counts"]==final["counts"]
    assert final["marker"]>=initial["marker"]+16
    assert not list(verified_choices(observer.records,concept,native_base,defer=scenario=="deferred"))
    for p in workspace.rglob("*.db"):
        with closing(sqlite3.connect(p.as_uri()+"?mode=ro",uri=True)) as db:
            assert db.execute("PRAGMA quick_check").fetchall()==[("ok",)]
            assert db.execute("PRAGMA foreign_key_check").fetchall()==[]
    lines=log.read_text(errors="replace").splitlines()
    def traces(prefix):
        return [{k:int(v) for k,v in re.findall(r"(\w+)=(-?\d+)",line)}
                for line in lines if line.startswith(prefix)]
    steps=traces("[G08 Predecision]")
    ticks=traces("[G08 Tick]")
    dispatch=traces("[G08 Dispatch]")
    advances=[s for s in steps if s["advanced"]==1]
    assert len(advances)==final["marker"]-initial["marker"],(initial,final,len(advances))
    assert len(advances)>=16
    assert all(s["begin"]<=s["preflight"]<=s["offer"]<=s["audit"]<=s["end"] for s in steps)
    assert all(t["begin"]<=t["end"] for t in ticks)
    assert all(d["begin"]<=d["end"] for d in dispatch)
    a,b=advances[0]["begin"],advances[15]["end"]
    inside=sum(max(0,min(t["end"],b)-max(t["begin"],a)) for t in ticks)
    intervals=[(p,q) for p,q in zip(ticks,ticks[1:]) if a<=p["end"]<=q["begin"]<=b]
    in_window=[s for s in steps if a<=s["begin"]<=s["end"]<=b]
    lanes={}
    for d in dispatch:
        if a<=d["begin"]<=d["end"]<=b:
            o=lanes.setdefault(str(d["lane"]),{"calls":0,"ms":0})
            o["calls"]+=1;o["ms"]+=d["end"]-d["begin"]
    result={"scenario":scenario,"layout":layout,"case":case,"source":candidate,"original_sha256":digest_expected,
            "binary_sha256":digest(binary.read_bytes()),"initial":initial,"final":final,"native_rows":len(initial_native[0]),
            "progress_units":len(advances),"first16":{"elapsed_ms":b-a,"inside_tick_ms":inside,
            "outside_recorded_ticks_ms":b-a-inside,"matched_pause_requested_ms":sum(p["pause"] for p,q in intervals),
            "matched_pause_elapsed_ms":sum(q["begin"]-p["end"] for p,q in intervals),"matched_pause_edges":len(intervals),
            "preflight_ms":sum(s["preflight"]-s["begin"] for s in in_window),
            "offer_ms":sum(s["offer"]-s["preflight"] for s in in_window),
            "audit_ms":sum(s["audit"]-s["offer"] for s in in_window),
            "stage_ms":sum(s["end"]-s["audit"] for s in in_window),"dispatch":lanes,
            "rotation_units":[s["units"] for s in advances[:16]]}}
    print(json.dumps(result,sort_keys=True))
    (output/"result.json").write_text(json.dumps(result,indent=2,sort_keys=True)+"\n")

if __name__=="__main__":
    main()
