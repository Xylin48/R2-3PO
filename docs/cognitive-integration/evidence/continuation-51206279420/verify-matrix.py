from collections import Counter
from contextlib import closing
from hashlib import file_digest
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

import r2_cognitive_mixed_adoption_matrix as matrix
import r2_cognitive_mixed_extended as mixed

def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()

def json_file(path):
    return json.loads(path.read_text(encoding="utf-8"))

def original(trial_root,trial,layout,deferred):
    m=matrix
    boundary=6
    assert trial["physical_layout"] == trial["trial"] == layout and trial["enabled"] is True
    assert m.valid_reasoning_observation(trial.get("model_observation"), strict=True)
    assert m.valid_semantic_backlog(trial.get("semantic_backlog"), layout, True)
    assert tuple(trial["terminal"]) == (m.APPLIED, 1, 53)
    recall, feedback, disputed = (trial[k] for k in ("foreground_recall_receipt", "feedback_revision_receipt", "disputed_followup"))
    assert recall and feedback and disputed
    assert (recall["candidate"], recall["result"]) == (disputed["candidate"], disputed["result"])
    assert feedback["event"] == recall["event"] and disputed["event"] != recall["event"]
    review = trial["full_host_review"]
    assert review and review["assessments"] == 53 and review["synthesis_pages"] == 27
    assert len(review["roots"]) == 53 and len(review["synthesis_ranges"]) == 27
    assert review["candidate"] == recall["candidate"]
    assert m.has_completed_review_offer(trial["model_observation"], review["candidate"], 53,
        deferred=deferred)
    if deferred:
        retry = review["retry"]
        assert retry and retry["first_pass_assessments"] == 52 and retry["first_pass_deferrals"] == 1
        assert retry["prior_dispositions_revisited"] == 53
        assert [retry["deferred_event"], retry["deferred_revision"]] == review["roots"][16]
        cut = review["restart_cut"]
        assert cut and cut["before_stop"] == cut["reopened"]
        assert cut["before_stop"]["event"] == retry["deferred_event"]
        assert cut["before_stop"]["revision"] == retry["deferred_revision"]
        assert cut["before_stop"]["receipt"] == retry["deferral_receipt"]
        assert len(cut["before_stop"]["assessed_prefix"]) == 16
        assert cut["next_native_event"] == retry["deferred_event"] + 1
        assert [cut["next_native_event"], cut["next_revision"]] == review["roots"][17]
        import math
        elapsed = cut["deferral_offer_to_restart_offer_ms"]
        assert type(elapsed) in (int,float) and math.isfinite(elapsed) and elapsed >= 0
        timing = retry["timing"]
        names = ("deferred_revisit_lower_ms", "deferred_revisit_upper_ms",
                 "first_to_adoption_offer_ms", "retry_offer_to_revisit_ms")
        assert all(type(timing[k]) in (int,float) and math.isfinite(timing[k]) and timing[k] >= 0 for k in names)
        assert timing[names[3]] <= timing[names[0]] <= timing[names[1]] <= timing[names[2]]
    else:
        assert review.get("retry") is None
    assert not trial["progress"]["cohorts"]["foreground"]["remaining"]
    if layout == "four-file":
        cut = trial["closed_projection"]
        assert cut and cut["acknowledged"] == cut["applied"] == cut["head"]
        assert cut["ack_digest"] == cut["applied_digest"]
    m.verify_retained_native(trial_root, trial, boundary, None)
    m.verify_trial_transcript(trial_root, trial, full_review=True, defer_review=deferred, malformed=False)

def inspect(archive,root,run,layout,terminal,info):
    scenario=info["scenario"]
    sanitize=info["san"]
    exit_status=int(terminal["status"]!="passed")
    trial = run / scenario / layout
    result_path=trial/"result.json"
    accepted=None
    if not exit_status:
        accepted=json_file(result_path)
        original(trial,accepted,layout,scenario=="deferred-review")
    else: assert terminal.get("message")

    common = run / "common-6"
    common_receipt = json_file(common / "common.json")
    common_workspace = common / "workspace"
    assert matrix.audit.verify_snapshot_manifest(common / "sealed") == common_receipt["manifest"]
    assert matrix.audit.verify_snapshot_manifest(common / "detached") == common_receipt["manifest"]
    original_rows, original_generation = mixed.native_snapshot(common_workspace)
    assert len(original_rows) == common_receipt["original_native_events"]
    assert original_generation.hex() == common_receipt["original_generation"]
    assert mixed.native_conversation_receipt(common_workspace) == common_receipt["native_conversations"]
    workspace = trial / "workspace"
    recovery={}
    for journal in workspace.rglob("*.db-journal"):
        # Only the newly extracted temporary copy can be recovered.
        assert exit_status != 0
        import sqlite3
        main=journal.with_name(journal.name[:-8])
        info=dict(journal=digest(journal),before=digest(main),bytes=journal.stat().st_size)
        with closing(sqlite3.connect(main.as_uri()+"?mode=rw",uri=True)) as recovered:
            assert recovered.execute("PRAGMA integrity_check").fetchall()==[("ok",)]
        info.update(after=digest(main),journal_remaining=journal.exists())
        recovery[str(main.relative_to(workspace))]=info
    rows, generation = mixed.native_snapshot(workspace)
    assert generation == original_generation and all(rows.get(k) == v for k,v in original_rows.items())
    archive_receipt = mixed.native_conversation_receipt(workspace)
    mixed.require_complete_archive(archive_receipt, rows, "independent-stopped-four-file")
    mixed.preserve_conversation_receipt(common_receipt["native_conversations"],
                                       archive_receipt, "independent-stopped-four-file")
    mixed.preserve_history(mixed.native_owner_history(common_workspace),
                          mixed.native_owner_history(workspace), "independent-stopped-four-file")
    tables = ("ci_concept_reasoning", "ci_extended_assessment", "ci_extended_synthesis",
              "ci_extended_deferred_v1", "ci_extended_decision_v1", "ci_extended_result_v1",
              "ci_extended_delivery_source_v1")
    path = mixed.semantic_path(workspace, "workspace", layout)
    assert (path == mixed.semantic_path(workspace, "knowledge", layout)) == (layout=="one-file")
    with closing(mixed.ro(path)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        counts = {table: db.execute("SELECT count(*) FROM " + table).fetchone()[0] for table in tables[:-2]}
        decisions = db.execute("SELECT state FROM ci_extended_decision_v1 ORDER BY state").fetchall()
        inventory = [r[0] for r in db.execute("SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name")]
        columns = {table: [r[1] for r in db.execute("PRAGMA table_info(" + table + ")")] for table in tables[:-2]}
    with closing(mixed.ro(mixed.semantic_path(workspace,"knowledge",layout))) as db:
        counts.update({table:db.execute("SELECT count(*) FROM "+table).fetchone()[0] for table in tables[-2:]})
    state = mixed.adoption_state(workspace, layout, allow_unstarted=True)
    logs = {}
    for log in sorted(trial.glob("phase-*.log")):
        lines = log.read_text(errors="replace").splitlines()
        tags = Counter(m.group(1) for line in lines if (m := re.search(r"(R2_[A-Z_]+)", line)))
        selected = [(i,line[:800]) for i,line in enumerate(lines,1) if re.search(
            r"reasoning|synthesis|assessment|foreground|adoption|storage|sqlite|scheduler", line, re.I)]
        logs[log.name] = {"sha256":digest(log),"lines":len(lines),"trace_tags":dict(tags),
                          "first":selected[:10],"last":selected[-35:]}
    assert sorted(logs) == ["phase-0.log","phase-1.log"]
    cut=None if scenario=="full-review" else json_file(trial/"deferred-before-restart.json")
    transcript = trial / "model-transcript.json"
    payload = json_file(transcript)
    records = payload.get("records", []) if isinstance(payload, dict) else payload
    from r2_cognitive_model_observation import transcript_receipt
    transport=transcript_receipt(transcript,records,transcript.read_bytes())
    matrix.read_model_transcript(trial,transport)
    stage_time={}
    for record in records:
        key=record["phase"]+"/"+record["stage"]
        elapsed=record["request_elapsed_ns"]
        stage=stage_time.setdefault(key,{"requests":0,"first_ns":elapsed,"last_ns":elapsed})
        stage["requests"]+=1
        stage["last_ns"]=elapsed
    append={f"Mixed workload appended observation {i:08d}." for i in range(34)}
    foreground={f"Mixed adoption fixture pass {phase} turn {i}"
                for phase,turns in ((0,2),(1,32)) for i in range(turns)}
    cohorts={"appended":{k for k,row in rows.items() if row[-2] in append},
             "foreground":{k for k,row in rows.items() if row[-2] in foreground}}
    backlog=mixed.progress(workspace,cohorts,prepared_layout=layout=="four-file",single_layout=layout=="one-file")
    print(counts,state,len(rows),len(records))
    for dbfile in workspace.rglob("*.db"):
        with closing(mixed.ro(dbfile)) as db:
            assert db.execute("pragma integrity_check").fetchall()==[("ok",)]
            assert db.execute("pragma foreign_key_check").fetchall()==[]
    try: projection=None if layout!='four-file' else mixed.projection_receipt(workspace,require_current=True,verify_current_rows=True)
    except ValueError as e: projection=dict(failure=str(e),observed=mixed.projection_receipt(workspace))
    result=dict(recovery=recovery,counts=counts,state=state,rows=len(rows),records=len(records),backlog=backlog,projection=projection,stages=stage_time,zip=digest(archive),inner=digest(root/"matched.tar.xz"))
    result.update(scenario=scenario,layout=layout,sanitized=sanitize,exit=exit_status,
        status=terminal["status"],feedback=any(r[-2]==mixed.CROWDED_FEEDBACK_QUERY for r in rows.values()),
        disputed=any(r[-2]==mixed.DISPUTED_QUERY for r in rows.values()),
        actual=mixed.extended_status(workspace,layout,allow_unstarted=True))
    if accepted:
        assert result["feedback"] and result["disputed"]
        assert result["actual"]==(matrix.APPLIED,1,53)
        assert all(len(c)==34 for c in cohorts.values())
        assert all(c["acknowledged"]==34 for c in backlog["cohorts"].values())
        if layout=="four-file":assert projection["current_rows_verified"]
        result.update(result_sha256=digest(result_path),review=accepted["full_host_review"])
    else: result["failure"]=terminal["message"].splitlines()[0]
    with closing(mixed.ro(mixed.semantic_path(workspace,"knowledge",layout))) as db:
        ((cand,),)=db.execute("SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
    with closing(mixed.ro(path)) as db:
        db.execute("BEGIN")
        result["audit"]=[list(r) for r in db.execute("SELECT visited,assessed,through_count FROM ci_extended_audit_cursor")]
        ((tid,),)=db.execute("SELECT id FROM ci_thread").fetchall()
        try: mixed.verify_review(db,records,tid,cand,common_receipt["bootstrap"]["native_base"],generation,defer=cut is not None)
        except (AssertionError,ValueError) as ex:
            import traceback
            result["review_rejection"]=str(traceback.extract_tb(ex.__traceback__)[-1].line)
            print(result["review_rejection"])
        else: result["review_complete"]=True
    if accepted:assert result.get("review_complete")
    if cut is None:return result
    from r2_cognitive_host_review import verified_choices, DEFER_ORDINAL
    seed_base=common_receipt["bootstrap"]["native_base"]
    candidate=cut["candidate"]; thread=cut["thread"]
    assert cut["generation"]==generation.hex() and cut["event"]==seed_base+DEFER_ORDINAL
    assert len(cut["assessed_prefix"])==DEFER_ORDINAL-1
    with closing(mixed.ro(path)) as db:
        db.execute("BEGIN")
        assert db.execute("SELECT version,receipt,native_id,revision,slot,hex(generation),hex(digest),hex(review),fence FROM ci_extended_deferred_v1 WHERE thread=?",(thread,)).fetchall()==[(cut["checkpoint_version"],cut["receipt"],cut["event"],cut["revision"],cut["slot"],cut["generation"].upper(),cut["digest"].upper(),cut["review"].upper(),cut["fence"])]
        assert db.execute("SELECT hex(seal) FROM ci_extended_deferral_seal_v1 WHERE receipt=?",(cut["receipt"],)).fetchall()==[(cut["seal"].upper(),)]
        prefix=db.execute("SELECT ordinal,native_id,revision,receipt,slot,version,lower(hex(digest)) FROM ci_extended_assessment WHERE thread=? AND start_version=? AND ordinal<=? ORDER BY ordinal",(thread,cut["session_start"],DEFER_ORDINAL-1)).fetchall()
        assert [list(row) for row in prefix]==cut["assessed_prefix"]
        sessions=db.execute("SELECT start_version,total,candidate FROM ci_extended_session WHERE thread=? ORDER BY start_version",(thread,)).fetchall()
        retries=db.execute("SELECT version,receipt,prior_start,prior_done,prior_deferred FROM ci_extended_retry_v1 WHERE thread=? ORDER BY version",(thread,)).fetchall()
        per_pass=db.execute("SELECT start_version,count(*),min(ordinal),max(ordinal) FROM ci_extended_assessment WHERE thread=? GROUP BY start_version ORDER BY start_version",(thread,)).fetchall()
    choices=[]
    for rec,req,stage,answer in verified_choices(records,candidate,seed_base,defer=True):
        if "extended_review" in answer:
            ch=answer["extended_review"]
            row=next(r for r in req["utterances"] if r["slot"]==ch["slot"])
            choices.append({"phase":rec["phase"],"ns":rec["request_elapsed_ns"],"pass":stage["review_pass"],"visited":stage["visited_roots"],"assessed":stage["explicitly_assessed"],"deferred":stage["deferred_roots"],"event":row["native_event"],"revision":row["source_revision"],"slot":ch["slot"],"kind":ch["kind"]})
    initial=[x for x in choices if x["phase"]=="initial_process" and x["kind"]=="defer"]
    restarted=[x for x in choices if x["phase"]=="restart_process"]
    assert initial and restarted
    assert (initial[-1]["event"],initial[-1]["revision"],initial[-1]["slot"])==(cut["event"],cut["revision"],cut["slot"])
    first=restarted[0]
    assert (first["pass"],first["visited"],first["assessed"],first["deferred"],first["event"])==(1,DEFER_ORDINAL,DEFER_ORDINAL-1,1,cut["event"]+1)
    partial={"cut":cut,"retained_prefix_verified":True,"first_restart_offer":first,"offer_interval_ms":(first["ns"]-initial[-1]["ns"])/1e6,"sessions":sessions,"retries":retries,"assessments_by_pass":per_pass,"offers":choices,"scope":"retained cut/prefix and observed restart offer; no separate reopened DB or terminal retry/adoption proof"}
    result["prefix"]=partial
    return result

info=json_file(Path(sys.argv[1]))
scenario=info["scenario"]
archive=Path("raw/%s.zip"%info["id"])
assert digest(archive)==info["sha"] and archive.stat().st_size==info["size"]
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    with zipfile.ZipFile(archive) as z:
        assert z.testzip() is None and z.namelist()==["matched.tar.xz"]
        z.extractall(root)
    with tarfile.open(root/"matched.tar.xz") as tar: tar.extractall(root,filter="data")
    assert (root/"revision").read_text().strip()==info["source"]
    code=int((root/"exit-status").read_text())
    assert code==info["exit"]
    run=root/"matched/run"
    journal=list(map(json.loads,(run/"matrix.jsonl").read_text().splitlines()))
    assert journal[0]["revision"]==info["source"] and journal[0]["scenarios"]==[scenario]
    assert journal[0]["sanitize"]==info["san"] and journal[0]["layouts"]==list(matrix.LAYOUTS)
    res={"exit":code,"inner":digest(root/"matched.tar.xz"),"layouts":{},"matched":False}
    for layout in matrix.LAYOUTS:
        begin,end=[z for z in journal if z.get("layout")==layout]
        assert begin["status"]=="started" and end["status"] in ("passed","failed")
        if end["status"]=="failed" and end.get("type")=="CalledProcessError":
            console=(root/"console.log").read_text(errors="replace")
            assert code and layout=="four-file" and "r2_ci_prepared_recurrent.h:20:5: error:" in console
            assert not (run/scenario/layout/"result.json").exists()
            res["layouts"][layout]={"status":"compile failure","error":next(l for l in console.splitlines() if "error:" in l)}
        else:
            res["layouts"][layout]=inspect(archive,root,run,layout,end,info)
    if not code:
        assert journal[-1]["status"]=="passed"
        report=json_file(run/"matrix-result.json")
        matrix.verify_semantic_matrix_transcripts(run,report,info["source"],[scenario],info["san"])
        trials=report["scenarios"][scenario]["trials"]
        for trial in trials:
            assert trial==json_file(run/scenario/trial["physical_layout"]/"result.json")
        res.update(matched=True,manifest=trials[0]["common_manifest_sha256"],report=digest(run/"matrix-result.json"))
    else:
        res["errors"]=[z["message"].splitlines()[0][:320] for z in journal if z["status"]=="failed"]
    Path(str(info["id"])+"-readback.json").write_text(json.dumps(res,sort_keys=True,indent=2)+"\n")
