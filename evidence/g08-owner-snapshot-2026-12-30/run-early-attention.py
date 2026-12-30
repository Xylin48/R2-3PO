#!/usr/bin/env python3
"""Original mixed deferred-review early comparison; not qualification.
Only the original harness wait is intercepted after restart event 43.
No source instrumentation, workload/pacing changes, or comparator substitution.
"""
from contextlib import closing, contextmanager
from pathlib import Path
from types import SimpleNamespace
import collections
import hashlib
import json
import os
import shutil
import sqlite3
import subprocess

import r2_offline_conversation_integration as fixture
from r2_cognitive_model_observation import canonical_bytes, transcript_receipt, read_model_transcript
from r2_cognitive_mixed_workload import validate_shutdown_log

CONTROL = "46eae71a4760a7daeb4e247af809fb5140ec6532"
CANDIDATE = "e5c9fce785c73324c8792eabc5946613392c5c52"
HEADERS = ("r2_ci_extended_state.h", "r2_ci_extended_assessment.h")
PINS = ("fc3fa63688e7ad349019860f3f734f72e9632547", "0038b22f1a216abe2f860bb4e09c310584663e29")
STOP = "G08 early deferred diagnostic boundary reached"
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def git(*args): return subprocess.check_output(["git", *args], text=True).strip()
def write(path,value): path.write_text(json.dumps(value,indent=2,sort_keys=True)+"\n")
def select(arm, overlays):
    for name in HEADERS:
        shutil.copyfile(overlays[arm]/name, name)
    expected = PINS if arm == "candidate" else tuple(git("rev-parse", CONTROL+":"+name) for name in HEADERS)
    assert tuple(git("hash-object",name) for name in HEADERS) == expected
    expected_changed = {"tests/r2_cognitive_mixed_extended.py"}
    if arm == "control": expected_changed.update(HEADERS)
    assert set(git("diff","--name-only").splitlines()) == expected_changed
    return dict(zip(HEADERS,expected))
@contextmanager
def model_server():
    server,thread=fixture.serve()
    try: yield f"http://127.0.0.1:{server.server_port}"
    finally:
        server.shutdown();server.server_close();thread.join(5)
def early_harness():
    path=Path("tests/r2_cognitive_mixed_extended.py")
    anchor="""                    await_condition(process, log_path, completed, timeout=args.wait_seconds,
                                    poll_interval=0.5)"""
    patch="""                    def observed_boundary():
                        with observer.lock:
                            for item in reversed(observer.records):
                                if item["phase"] != "restart_process" or item["response"] is None or item["stage"] != "concept_reasoning":
                                    continue
                                try:
                                    offer=json.loads(item["request"]["messages"][-1]["content"])["extended_semantic_review"]
                                except (KeyError,TypeError,ValueError):
                                    continue
                                if offer.get("review_pass")==1 and offer.get("next_native_event")==43:
                                    (base/"scoped-clock.json").write_text(json.dumps({"started_ns":observer.started_ns,"final_ordinal":item["ordinal"],"event":43}))
                                    return True
                        return False
                    await_condition(process,log_path,observed_boundary,timeout=args.wait_seconds,poll_interval=.5)
                    stop_trial(process)
                    raise SystemExit("G08 early deferred diagnostic boundary reached")
"""
    text=path.read_text()
    assert text.count(anchor)==1
    path.write_text(text.replace(anchor,patch+anchor))
def stopped_projection(workspace):
    # Original receipt checks remain intact. For an early pending cut,
    # authenticate the exact unacknowledged source groups on stopped copies.
    from r2_cognitive_compatibility_common import projection_ro
    from r2_cognitive_split_index_experiment import load_manifest
    from r2_cognitive_projection_group_delivery_experiment import (
        source_cursor, target_cursor, group_head_tx, read_group_tx)
    cut=m.projection_receipt(workspace,require_current=False,verify_current_rows=True)
    assert cut["current_rows_verified"] == (cut["head"]==cut["applied"]==cut["acknowledged"])
    groups=[]
    if not cut["current_rows_verified"]:
        split=workspace/"cognitive-prepared";delivery=load_manifest(split)
        with closing(projection_ro(split/"episodic.db")) as source, closing(projection_ro(split/"knowledge.db")) as target:
            source.execute("BEGIN");target.execute("BEGIN")
            ack=source_cursor(source,delivery);applied=target_cursor(target,delivery,source)
            head=group_head_tx(source,delivery.binding)
            assert (ack[0],applied[0],head)==(cut["acknowledged"],cut["applied"],cut["head"])
            assert ack[1].hex()==cut["ack_digest"] and applied[1].hex()==cut["applied_digest"]
            after=ack[0]
            while after<head:
                group=read_group_tx(source,delivery.binding,after)
                assert group is not None and group.first==after+1 and group.last<=head
                groups.append({"first":group.first,"last":group.last,"digest":group.digest.hex(),
                               "events":[[e.entity,e.operation] for e in group.events],
                               "target_applied":group.last<=applied[0]})
                after=group.last
            assert after==head
    cut["unacknowledged_groups"]=groups
    return cut

def report(trial, arm, common):
    workspace=trial/"workspace"
    payload=(trial/"model-transcript.json").read_bytes()
    records=json.loads(payload)["records"]
    receipt=transcript_receipt(trial/"model-transcript.json",records,payload)
    read_model_transcript(trial,receipt)
    clock=json.loads((trial/"scoped-clock.json").read_text())
    assert clock["event"]==43
    hits=[]
    for r in records:
        if r["phase"]!="restart_process" or r["stage"]!="concept_reasoning": continue
        try: offer=json.loads(r["request"]["messages"][-1]["content"])["extended_semantic_review"]
        except (KeyError,TypeError,ValueError): continue
        if offer.get("review_pass")==1 and offer.get("next_native_event") in range(36,44):
            hits.append((offer["next_native_event"],r))
    assert [event for event,r in hits]==list(range(36,44))
    assert all(r["response"] is not None for event,r in hits)
    assert hits[-1][1]["ordinal"]==clock["final_ordinal"]
    for phase in (0,1): validate_shutdown_log((trial/f"phase-{phase}.log").read_text(),True)
    assert json.loads((trial/"binary-identity.json").read_text())=={"before":sha(trial/"r2-offline-conversation"),"after":sha(trial/"r2-offline-conversation")}
    rows,generation=m.native_snapshot(workspace)
    assert len(rows)==4230 and generation==common["generation"]
    assert all(rows.get(k)==v for k,v in common["rows"].items())
    with closing(sqlite3.connect(f"file:{workspace/'cognitive-workspace.db'}?mode=ro",uri=True)) as db:
        assess=db.execute("SELECT thread,start_version,ordinal,ref,receipt,slot,version,hex(generation),native_id,observation,revision,hex(digest),kind,note,hex(prior),hex(chain) FROM ci_extended_assessment ORDER BY thread,start_version,ordinal").fetchall()
    assert len(assess)==24
    dbs=sorted(workspace.rglob("*.db"))
    assert len(dbs)==9,dbs
    for dbp in dbs:
        with closing(sqlite3.connect(f"file:{dbp}?mode=ro",uri=True)) as db:
            assert db.execute("PRAGMA integrity_check").fetchall()==[("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
    cut=stopped_projection(workspace)
    marker=workspace/"R2/.r2-cognitive-set-v1"
    assert marker.is_file() and marker.read_bytes()[:8]==b"R2CISET1"
    windows=[(b["request_elapsed_ns"]-a["request_elapsed_ns"])/1e9 for (_,a),(_,b) in zip(hits,hits[1:])]
    assert all(v>0 for v in windows)
    first=hits[0][1]["request_elapsed_ns"];last=hits[-1][1]["request_elapsed_ns"]
    fg=[r for r in records if r["stage"]=="foreground_answer"]
    assert len(fg)==34 and all(r["response"] is not None for r in fg)
    pair=lambda r:[hashlib.sha256(canonical_bytes(r[k])).hexdigest() for k in ("request","response")]
    result={"source":CONTROL if arm=="control" else CANDIDATE,"arm":arm,
            "scope":"bounded actual original four-file deferred host through restart event 43; not qualification",
            "native_count":len(rows),"native_generation":generation.hex(),
            "native_sha256":hashlib.sha256(repr(rows).encode()).hexdigest(),
            "common_manifest":common["manifest"]["manifest_sha256"],
            "binary_sha256":sha(trial/"r2-offline-conversation"),"witness_sha256":sha(marker),
            "database_sha256":{str(p.relative_to(workspace)):sha(p) for p in dbs},
            "projection":cut,"assessments":assess,"windows_s":windows,
            "elapsed_s":sum(windows),"foreground_requests": [pair(r) for r in fg],
            "restart_reasoning": [pair(r) for _,r in hits],
            "formation_in_window":sum(r["stage"]=="formation" and first<=r["request_elapsed_ns"]<last for r in records),
            "transcript":receipt}
    write(trial/"early-report.json",result)
    return result
def main():
    root=Path(os.environ["RUNNER_TEMP"])/"deferred-early";root.mkdir()
    sanitize=os.environ["BUILD_MODE"]=="sanitized"
    order=("control","candidate") if os.environ["ARM_ORDER"]=="control-first" else ("candidate","control")
    assert git("rev-parse","HEAD")==CANDIDATE
    assert set(git("diff","--name-only",CONTROL,CANDIDATE).splitlines())==set(HEADERS)
    assert tuple(git("hash-object",name) for name in HEADERS)==PINS
    original_pins={"tests/r2_cognitive_mixed_adoption_matrix.py":"80e167ec098922da961f49fb27212f8691390e6c",
                   "tests/r2_cognitive_mixed_extended.py":"2c9716a00e1a4225752f2f3882031f19d403d41f",
                   "tests/r2_ci_prepared_host_experiment.h":"4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c",
                   "tests/r2_offline_conversation_integration.py":"573b60017c189766d02812fe9a9e03e7901b44dd",
                   "r2_ci_prepared_scheduler.h":"73d276b52fa0f67b95545457ebc65bd829182c1d"}
    assert all(git("hash-object",p)==v for p,v in original_pins.items())
    overlays={arm:root/(arm+"-overlay") for arm in order}
    for arm in order: overlays[arm].mkdir()
    for name in HEADERS:
        shutil.copyfile(name,overlays["candidate"]/name)
        (overlays["control"]/name).write_bytes(subprocess.check_output(["git","show",CONTROL+":"+name]))
    early_harness()
    # Load the original matrix only after installing the diagnostic stop.
    # Assert the active function actually contains the stop; never fall
    # through to an unbounded qualification by importing before patching.
    global m
    import r2_cognitive_mixed_adoption_matrix as m
    assert STOP in m.mixed_run.__code__.co_consts
    actual_mixed=m.mixed_run
    def verified_mixed(base,binary,*args,**kwargs):
        before=sha(binary)
        try: return actual_mixed(base,binary,*args,**kwargs)
        finally:
            assert sha(binary)==before
            write(base/"binary-identity.json",{"before":before,"after":sha(binary)})
    m.mixed_run=verified_mixed
    control_pins=select("control",overlays)
    worker={"kernel":os.uname().release,"affinity":len(os.sched_getaffinity(0)),
            "cpuinfo":next(line.strip() for line in Path("/proc/cpuinfo").read_text().splitlines() if line.startswith("model name")),
            "cc":subprocess.check_output(["cc","--version"],text=True).splitlines()[0],
            "sqlite":sqlite3.sqlite_version}
    write(root/"execution.json",{"order":order,"sanitize":sanitize,"worker":worker,"control":CONTROL,
          "candidate":CANDIDATE,"original_pins":original_pins,"control_headers":control_pins,
          "candidate_headers":dict(zip(HEADERS,PINS)),"harness_patch":git("diff","--","tests/r2_cognitive_mixed_extended.py"),
          "harness_sha256":sha(Path("tests/r2_cognitive_mixed_extended.py"))})
    with model_server() as url: common=m.prepare_common(root/"common-6",url,6,sanitize)
    reports={}
    for arm in order:
        pins=select(arm,overlays)
        trial=root/arm/"four-file";trial.parent.mkdir()
        with model_server() as url:
            args=SimpleNamespace(boundary=6,installed_native=True,correct_before_publication=False,
              feedback_revision=True,source_fault=None,defer_review=True,crowd_recall=True,
              history=4096,turns=32,interval=.5,wait_seconds=900)
            try: m.run_trial(trial,common,"four-file",url,args,sanitize)
            except SystemExit as e:
                assert str(e)==STOP and not getattr(e,"__notes__",None)
            else: raise AssertionError("requested diagnostic stop not intercepted")
        r=report(trial,arm,common)
        r["headers"]=pins
        reports[arm]=r
        print(arm,r["elapsed_s"],r["projection"],flush=True)
    a,b=reports["control"],reports["candidate"]
    assert a["common_manifest"]==b["common_manifest"]
    # Do not silently equate differing foreground inputs or observation/chain fields.
    semantics=lambda r:[(x[:9],x[10:14]) for x in r["assessments"]]
    write(root/"paired-report.json",{"order":order,"sanitize":sanitize,"worker":worker,
        "reports":reports,"comparison":{
        "same_native":a["native_sha256"]==b["native_sha256"],
        "same_assessment_rows":a["assessments"]==b["assessments"],
        "same_assessment_semantics":semantics(a)==semantics(b),
        "same_restart_reasoning":a["restart_reasoning"]==b["restart_reasoning"],
        "matching_foreground_pairs":sum(x==y for x,y in zip(a["foreground_requests"],b["foreground_requests"])),
        "current_both":all(r["projection"]["current_rows_verified"] for r in reports.values()),
        "elapsed_ratio":b["elapsed_s"]/a["elapsed_s"]}})
if __name__=="__main__": main()
