"""Give the original host a byte-exact hot-journal clone and observe its real recovery."""
from contextlib import closing
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import time
from types import SimpleNamespace

from auth_second import PREFIX, authenticate
from authentic_boundary import boundary, db_ro, digest, encode, inventory
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import deferred_restart_choice
from r2_cognitive_layout_fixture import activate_environment
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation
from r2_cognitive_prepared_cut_verification import RECEIPT
import r2_offline_conversation_integration as fixture

BOUND=45
JOURNAL=Path("cognitive-prepared/knowledge.db-journal")


def save(path, value):
    path.write_text(encode(value)+"\n")


def run(root, raw, original_source):
    reference,info=authenticate(raw,root/"input")
    untouched=root/"input/raw"/PREFIX
    native=native_snapshot(reference)
    (thread,version),=info["state"]["checkpoint"]
    assert (thread,version)==(1,61)
    with closing(db_ro(reference/"cognitive-workspace.db")) as db:
        (candidate,),=db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
    evidence=root/"evidence"
    executable=fixture.compile_core(evidence,source_root=original_source,accelerate_reflection=False,
                                    prepared_layout=True,accelerate_cognitive_model=True)
    work=evidence/"workspace"
    shutil.copytree(untouched,work,dirs_exist_ok=True)
    raw_pin=inventory(untouched)
    assert inventory(work)==info["raw_inventory"]==raw_pin
    assert (work/JOURNAL).stat().st_size==29240
    observer=ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    server,worker=fixture.serve()
    log=evidence/"native.log"
    samples=[]
    endpoint="45-second-window"
    group=info["pending"]
    try:
        env=fixture.runtime_environment(work,f"http://127.0.0.1:{server.server_port}",8192)
        activate_environment(env,"four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)),log.open("w") as out:
            fixture.LocalOllama.request_observer=observer
            fixture.LocalOllama.compatibility_reasoning=lambda payload:deferred_restart_choice(
                payload,candidate,info["native_base"],before_restart=False)
            start=time.monotonic_ns()
            process=subprocess.Popen([str(executable)],cwd=work,env=env,stdin=subprocess.PIPE,
                                     stdout=out,stderr=subprocess.STDOUT,text=True)
            try:
                while process.poll() is None and time.monotonic_ns()-start<BOUND*10**9:
                    journal=(work/JOURNAL).exists()
                    try:
                        with closing(db_ro(work/"cognitive-prepared/episodic.db")) as src:
                            (ack,),=src.execute("SELECT after_id FROM r2_ci_projection_group_ack_v1 WHERE id=1").fetchall()
                    except sqlite3.OperationalError as error:
                        if "locked" not in str(error).lower() and "busy" not in str(error).lower():
                            raise
                    else:
                        samples.append(dict(at_ns=time.monotonic_ns()-start,journal_exists=journal,ack=ack))
                        if ack>=group["last"] and not journal:
                            endpoint="native-hot-journal-recovery-and-original-group-ack"
                            break
                    time.sleep(.1)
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
        observer.retain(evidence/"model-transcript.json")
        server.shutdown()
        server.server_close()
        worker.join(5)
    assert inventory(untouched)==raw_pin
    save(evidence/"samples.json",samples)
    out=dict(endpoint=endpoint,exit=process.returncode,input_files=raw_pin,
             native_after_files=inventory(work),original_source=info["original_source"],
             original_pending=group,binary_sha256=digest(executable))
    save(evidence/"result.json",out)
    if not (work/JOURNAL).exists():
        out["native_state"]=boundary(work)
        assert native_snapshot(work)==native
        with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
            target=db.execute(f"SELECT digest FROM {RECEIPT} WHERE first=? AND last=?",
                              (group["first"],group["last"])).fetchall()
        assert target==([(bytes.fromhex(group["digest"]),)] if out["native_state"]["projection"]["applied"]>=7592 else [])
        out["native_receipt"]=target
    save(evidence/"result.json",out)
    print(encode({k:v for k,v in out.items() if not k.endswith("files")}),flush=True)
    assert process.returncode==0


if __name__=="__main__":
    run(*(Path(x).resolve() for x in sys.argv[1:]))
