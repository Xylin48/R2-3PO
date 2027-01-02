"""Measure actual optional-lane choices from the authenticated successor cut."""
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
from r2_cognitive_host_review import deferred_restart_choice, verified_choices
from r2_cognitive_layout_fixture import activate_environment
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation
from verify_refresh_archive import extract
import r2_offline_conversation_integration as fixture


def run(raw, source, root):
    donors = {
        "dcd1a88a5bb4c29b307c4b42de7b99091be57addf805b416617039db5284c175":
            ("workspace/", 20, 3643, 3643, 3),
        "300c2018441d32a6916e6904f6971c3b97b939e9d9c256fb3b614746a5915ada":
            ("evidence/original/workspace/", 18, 2984, 2983, 2),
    }
    prefix, count_at_entry, head_at_entry, applied_at_entry, new_assessments = donors[digest(raw)]
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        original=extract(archive,prefix,root/"original")
    start=boundary(original)
    assert start["counts"]==[(2,count_at_entry)] and start["checkpoint"]==[(1,count_at_entry+2)]
    assert not start["decisions"]
    cut=start["projection"]
    assert (cut["head"],cut["applied"],cut["acknowledged"]) == (head_at_entry,applied_at_entry,applied_at_entry)
    pin=inventory(original)
    native=native_snapshot(original)
    assert len(native[0])==4230
    out=root/"evidence"
    binary=fixture.compile_core(out,source_root=source,accelerate_reflection=False,
                                prepared_layout=True,accelerate_cognitive_model=True)
    work=out/"workspace"
    shutil.copytree(original,work,dirs_exist_ok=True)
    assert inventory(work)==pin
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        (candidate,),=db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
    observer=ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    server,thread=fixture.serve()
    log=out/"native.log"
    endpoint="105-second-window"
    try:
        env=fixture.runtime_environment(work,f"http://127.0.0.1:{server.server_port}",8192)
        activate_environment(env,"four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)), log.open("w") as stream:
            fixture.LocalOllama.request_observer=observer
            fixture.LocalOllama.compatibility_reasoning=lambda payload:deferred_restart_choice(
                payload,candidate,18,before_restart=False)
            launch=time.monotonic_ns()
            child=subprocess.Popen([str(binary)],cwd=work,env=env,stdin=subprocess.PIPE,
                                   stdout=stream,stderr=subprocess.STDOUT,text=True)
            try:
                while child.poll() is None and time.monotonic_ns()-launch<105*10**9:
                    with closing(db_ro(work/"cognitive-workspace.db")) as db:
                        (count,),=db.execute("SELECT count(*) FROM ci_extended_assessment").fetchall()
                    if count>=count_at_entry+new_assessments:
                        endpoint="target-durable-assessments"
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
        fixture.LocalOllama.request_observer=None
        observer.retain(out/"model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
    assert inventory(original)==pin and native_snapshot(work)==native
    end=boundary(work)
    result=dict(initial=start,final=end,endpoint=endpoint,exit=child.returncode,
                launch_ns=launch,observer_started_ns=observer.started_ns,
                original_choices=len(list(verified_choices(observer.records,candidate,18,defer=True))))
    (out/"choice-result.json").write_text(encode(result)+"\n")
    print(encode(result),flush=True)
    assert child.returncode==0 and not any(marker in log.read_text(errors="replace") for marker in (
        "ERROR: AddressSanitizer","LeakSanitizer","runtime error:"))


if __name__=="__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
