"""Continue the actual released claim through original deferred retry and independent ACK."""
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
from r2_cognitive_layout_fixture import activate_environment
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_workload_progress import progress
from run_claim_restart import job_state
from verify_refresh_archive import extract
import r2_offline_conversation_integration as fixture


def save(path,value):
    path.write_text(encode(value)+"\n")


def run(root,raw,source):
    assert digest(raw)=="1351d1eba5cb9f859fd8c847b5f8644c0ecda8b5c2fa345cc3189640451c0f4c"
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        original=extract(archive,"workspace/",root/"input")
    state=boundary(original)
    assert state["projection"]["head"]==7625 and state["projection"]["current_rows_verified"]
    input_owned=job_state(original,433)
    input_foreign=job_state(original,432)
    assert input_owned==(433,382,3,1,None,1) and input_foreign==(432,381,2,1,None,1)
    before=native_snapshot(original)
    pin=inventory(original)
    evidence=root/"evidence"
    binary=fixture.compile_core(evidence,source_root=source,accelerate_reflection=False,prepared_layout=True,
                                accelerate_cognitive_model=True)
    work=evidence/"workspace"
    shutil.copytree(original,work,dirs_exist_ok=True)
    assert inventory(work)==pin
    endpoint="60-second-window"
    server,worker=fixture.serve()
    log=evidence/"native.log"
    samples=[]
    try:
        env=fixture.runtime_environment(work,f"http://127.0.0.1:{server.server_port}",8192)
        activate_environment(env,"four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)),log.open("w") as stream:
            initial=time.monotonic_ns()
            process=subprocess.Popen([str(binary)],cwd=work,env=env,stdin=subprocess.PIPE,
                                     stdout=stream,stderr=subprocess.STDOUT,text=True)
            try:
                while process.poll() is None and time.monotonic_ns()-initial < 60*10**9:
                    target=job_state(work,433)
                    samples.append([time.monotonic_ns()-initial,target])
                    if target[2]==5:
                        endpoint="released-job-published-and-acknowledged"
                        break
                    time.sleep(.2)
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
        server.shutdown()
        server.server_close()
        worker.join(5)
    save(evidence/"retry-live-samples.json",samples)
    assert native_snapshot(work)==before and inventory(original)==pin
    assert job_state(work,432)==input_foreign
    outcome=job_state(work,433)
    actual=progress(work,{"prior_interrupted":{382},"foreign":{381}},trace_cohorts=("prior_interrupted","foreign"),
                    prepared_layout=True)
    if endpoint=="released-job-published-and-acknowledged":
        assert outcome[2]==5 and outcome[3]>1 and actual["event_stages"][382]["acknowledged"]
    result=dict(endpoint=endpoint,exit=process.returncode,input_owned=input_owned,output_owned=outcome,
                foreign=input_foreign,receipt=actual["event_stages"],projection=boundary(work)["projection"],
                binary_sha256=digest(binary))
    save(evidence/"retry-result.json",result)
    print(encode(result),flush=True)
    assert process.returncode==0


if __name__=="__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
