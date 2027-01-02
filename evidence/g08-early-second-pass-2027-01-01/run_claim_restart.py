"""Verify a genuine new claim's same-directory restart and the original foreign claim's guard."""
from contextlib import closing
import json
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time
from types import SimpleNamespace

from auth_second import authenticate
from authentic_boundary import boundary, db_ro, encode, inventory
from r2_cognitive_compatibility import await_condition, native_snapshot
from r2_cognitive_layout_fixture import activate_environment
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
import r2_offline_conversation_integration as fixture


def save(path,value):
    path.write_text(encode(value)+"\n")


def job_state(work,id):
    with closing(db_ro(work/"cognitive-queue.db")) as conn:
        return conn.execute("SELECT j.id,j.native_id,j.state,j.attempt,j.episode, o.owner IS NOT NULL "
                            "FROM ci_job j LEFT JOIN ci_job_claim_owner o ON o.job=j.id AND o.attempt=j.attempt "
                            "WHERE j.id=?",(id,)).fetchone()


def stop(process):
    if process.poll() is None:
        try:
            stop_trial(process)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
    process.stdin.close()


def run(root,raw,source):
    original,auth=authenticate(raw,root/"original")
    assert auth["state"]["projection"]["head"]==7592
    native=native_snapshot(original)
    pin=inventory(original)
    evidence=root/"evidence"
    binary=fixture.compile_core(evidence,source_root=source,accelerate_reflection=False,prepared_layout=True,
                                accelerate_cognitive_model=True)
    work=evidence/"workspace"
    shutil.copytree(original,work,dirs_exist_ok=True)
    assert inventory(work)==pin
    original_job=job_state(work,432)
    assert original_job==(432,381,2,1,None,1)
    server,worker=fixture.serve()
    cut=None
    report=dict(input_job=original_job,original_group=auth["pending"])
    try:
        env=fixture.runtime_environment(work,f"http://127.0.0.1:{server.server_port}",8192)
        activate_environment(env,"four-file")
        env["R2_G08_INTERRUPT_DURABLE_NEW_CLAIM"]="1"
        crash=evidence/"interrupted.log"
        with model_controls(SimpleNamespace(feedback_revision=True)),crash.open("w") as output:
            child=subprocess.Popen([str(binary)],cwd=work,env=env,stdin=subprocess.PIPE,stdout=output,
                                   stderr=subprocess.STDOUT,text=True)
            try:
                await_condition(child,crash,lambda:"G08_CLAIM_CUT " in crash.read_text(errors="replace"),
                                timeout=45,poll_interval=.1)
                (cut,attempt),=[tuple(map(int,m.groups())) for m in re.finditer(
                    r"G08_CLAIM_CUT (\d+) (\d+)",crash.read_text(errors="replace"))]
                assert cut>432
                before_kill=job_state(work,cut)
                assert before_kill[2:]==(2,attempt,None,1)
            finally:
                if child.poll() is None:
                    child.kill()
                    child.wait()
                child.stdin.close()
        report.update(interrupted_job=before_kill, interrupted_exit=child.returncode,
                      new_claim_same_dir_inode=work.stat().st_ino)
        save(evidence/"claim-result.json",report)
        env.pop("R2_G08_INTERRUPT_DURABLE_NEW_CLAIM")
        replay=evidence/"restart.log"
        with model_controls(SimpleNamespace(feedback_revision=True)),replay.open("w") as output:
            started=time.monotonic_ns()
            process=subprocess.Popen([str(binary)],cwd=work,env=env,stdin=subprocess.PIPE,stdout=output,
                                     stderr=subprocess.STDOUT,text=True)
            seen=[]
            try:
                while process.poll() is None and time.monotonic_ns()-started<60*10**9:
                    old=job_state(work,432)
                    new=job_state(work,cut)
                    seen.append([time.monotonic_ns()-started,old,new])
                    witness=replay.read_text(errors="replace")
                    if new[2]!=2 and "G08_CLAIM_PROOF 432 1 0" in witness and f"G08_CLAIM_PROOF {cut} {attempt} 1" in witness:
                        break
                    time.sleep(.2)
            finally:
                stop(process)
        save(evidence/"claim-samples.json",seen)
        stopped=job_state(work,cut)
        report.update(reopened_job=stopped,foreign_job=job_state(work,432),restart_exit=process.returncode,
                      projection=boundary(work)["projection"],proof_events=[list(map(int,m.groups())) for m in
                      re.finditer(r"G08_CLAIM_PROOF (\d+) (\d+) ([01])",replay.read_text(errors="replace"))])
        save(evidence/"claim-result.json",report)
        print(encode(report),flush=True)
        assert process.returncode==0 and child.returncode==-signal.SIGKILL
        assert work.stat().st_ino==report["new_claim_same_dir_inode"]
        assert native_snapshot(work)==native and inventory(original)==pin
    finally:
        server.shutdown()
        server.server_close()
        worker.join(5)


if __name__=="__main__":
    run(*(Path(x).resolve() for x in sys.argv[1:]))
