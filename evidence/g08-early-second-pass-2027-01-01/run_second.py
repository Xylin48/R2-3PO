"""Resume three original second-pass assessments from one authenticated leak-run cut."""
from contextlib import closing
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import time
from types import SimpleNamespace

from auth_second import authenticate
from authentic_boundary import boundary, db_ro, digest, encode, inventory
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import deferred_restart_choice, verified_choices
from r2_cognitive_layout_fixture import activate_environment
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation
from r2_cognitive_prepared_cut_verification import RECEIPT
import r2_offline_conversation_integration as fixture

BOUND = 120


def save(path, value):
    path.write_text(encode(value)+"\n")


def preserved(work):
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        return tuple(db.execute(sql).fetchall() for sql in (
            "SELECT * FROM ci_extended_deferred_v1 ORDER BY receipt",
            "SELECT * FROM ci_extended_retry_v1 ORDER BY receipt",
            "SELECT * FROM ci_concept_reasoning WHERE id<=60 ORDER BY id",
            "SELECT * FROM ci_concept_reasoning_source WHERE receipt<=60 ORDER BY receipt,slot",
            "SELECT * FROM ci_extended_assessment WHERE receipt<=60 ORDER BY receipt"))


def run(arm, scope, source, original, info):
    arm.mkdir()
    native=native_snapshot(original)
    pin=inventory(original)
    protected=preserved(original)
    executable=fixture.compile_core(arm,source_root=source,accelerate_reflection=False,
                                    prepared_layout=True,accelerate_cognitive_model=True)
    work=arm/"workspace"
    shutil.copytree(original,work,dirs_exist_ok=True)
    assert inventory(work)==pin
    assert boundary(work)==info["state"]
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        (candidate,),=db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
    model=ModelObservation(fixture.CONVERSATION_OPENING)
    model.set_phase("restart_process")
    server,thread=fixture.serve()
    endpoint="120-second-window"
    log=arm/"native.log"
    try:
        env=fixture.runtime_environment(work,f"http://127.0.0.1:{server.server_port}",8192)
        activate_environment(env,"four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)),log.open("w") as stream, (
                arm/"samples.jsonl").open("w",buffering=1) as samples:
            fixture.LocalOllama.request_observer=model
            fixture.LocalOllama.compatibility_reasoning=lambda payload:deferred_restart_choice(
                payload,candidate,info["native_base"],before_restart=False)
            started=time.monotonic_ns()
            process=subprocess.Popen([str(executable)],cwd=work,env=env,stdin=subprocess.PIPE,
                                       stdout=stream,stderr=subprocess.STDOUT,text=True)
            try:
                while process.poll() is None and time.monotonic_ns()-started<BOUND*10**9:
                    try:
                        with closing(db_ro(work/"cognitive-workspace.db")) as workspace:
                            (count,),=workspace.execute("SELECT count(*) FROM ci_extended_assessment WHERE start_version=56").fetchall()
                        with closing(db_ro(work/"cognitive-prepared/episodic.db")) as episodic:
                            (ack,),=episodic.execute("SELECT after_id FROM r2_ci_projection_group_ack_v1 WHERE id=1").fetchall()
                    except sqlite3.OperationalError as error:
                        if "locked" not in str(error).lower() and "busy" not in str(error).lower():
                            raise
                    else:
                        samples.write(json.dumps(dict(at_ns=time.monotonic_ns()-started,second_pass=count,ack=ack))+"\n")
                        if count>=9 and ack>=7592:
                            endpoint="three-new-second-pass-assessments"
                            break
                    time.sleep(.25)
            finally:
                if process.poll() is None:
                    try:
                        stop_trial(process)
                    finally:
                        if process.poll() is None:
                            process.kill()
                            process.wait()
                process.stdin.close()
    finally:
        fixture.LocalOllama.request_observer=None
        model.retain(arm/"model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
    after=boundary(work)
    assert preserved(work)==protected and inventory(original)==pin and native_snapshot(work)==native
    assert after["counts"][0]==(2,52)
    assert not after["synthesis"] and not after["decisions"]
    group=info["pending"]
    with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
        received=db.execute(f"SELECT digest FROM {RECEIPT} WHERE first=? AND last=?",
                            (group["first"],group["last"])).fetchall()
    assert received==([(bytes.fromhex(group["digest"]),)] if after["projection"]["applied"]>=7592 else [])
    record=dict(scope=scope,endpoint=endpoint,exit=process.returncode,entry_pin=pin,after=after,
                pending_target_receipt=received,binary_sha256=digest(executable),started_ns=started,
                observer_started_ns=model.started_ns,
                exact_scripted_responses=len(list(verified_choices(model.records,candidate,info["native_base"],defer=True))))
    save(arm/"result.json",record)
    print(encode({k:v for k,v in record.items() if k!="entry_pin"}),flush=True)
    assert process.returncode==0 and not any(marker in log.read_text(errors="replace") for marker in (
        "ERROR: AddressSanitizer","LeakSanitizer","runtime error:"))


if __name__=="__main__":
    root,raw,historical,clean,observed=(Path(arg).resolve() for arg in sys.argv[1:])
    root.mkdir(exist_ok=True)
    out=root/"evidence"
    out.mkdir(exist_ok=True)
    original,info=authenticate(raw,root/"input")
    save(out/"authenticated-input.json",info)
    failed=[]
    for scope,source in (("historical",historical),("later-clean",clean),("later-observed",observed)):
        arm=out/scope
        try:
            run(arm,scope,source,original,info)
        except Exception:
            import traceback
            (arm/"driver-error.txt").write_text(traceback.format_exc())
            print(scope,traceback.format_exc(),flush=True)
            failed.append(scope)
    save(out/"completed.json",dict(failed_arms=failed))
    raise SystemExit(bool(failed))
