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

def read_archive(archive, root, revision, sanitize):
    with zipfile.ZipFile(archive) as z:
        assert z.testzip() is None
        assert z.namelist() == ["r2-individual-full.tar.xz"]
        with z.open(z.namelist()[0]) as src, (root / "source.tar.xz").open("xb") as dst:
            shutil.copyfileobj(src, dst)
    with tarfile.open(root / "source.tar.xz") as tar:
        tar.extractall(root, filter="data")
    assert (root / "revision").read_text().strip() == revision
    exit_status = int((root / "exit-status").read_text())
    assert exit_status == 1
    console = (root / "console.log").read_text(errors="replace")
    if exit_status: assert "Traceback (most recent call last)" in console
    run = root / "run"
    started, terminal = map(json.loads, (run / "individual.jsonl").read_text().splitlines())
    assert (started["status"], started["revision"], started["layout"], started["scenario"],
            started["sanitize"], started["history"], started["turns"], started["interval"],
            started["wait_seconds"]) == ("started", revision, "four-file", scenario,
                                         sanitize, 4096, 32, .5, 900)
    assert terminal["status"] == ("failed" if exit_status else "passed")
    trial = run / scenario / "four-file"
    result_path=trial/"result.json"
    accepted=None
    assert not result_path.exists() or terminal.get("message")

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
    path = mixed.semantic_path(workspace, "workspace", "four-file")
    assert path != mixed.semantic_path(workspace, "knowledge", "four-file")
    with closing(mixed.ro(path)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        counts = {table: db.execute("SELECT count(*) FROM " + table).fetchone()[0] for table in tables[:-2]}
        decisions = db.execute("SELECT state FROM ci_extended_decision_v1 ORDER BY state").fetchall()
        inventory = [r[0] for r in db.execute("SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name")]
        columns = {table: [r[1] for r in db.execute("PRAGMA table_info(" + table + ")")] for table in tables[:-2]}
    with closing(mixed.ro(mixed.semantic_path(workspace,"knowledge","four-file"))) as db:
        counts.update({table:db.execute("SELECT count(*) FROM "+table).fetchone()[0] for table in tables[-2:]})
    state = mixed.adoption_state(workspace, "four-file", allow_unstarted=True)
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
    backlog=mixed.progress(workspace,cohorts,prepared_layout=True)
    print(counts,state,len(rows),len(records))
    assert not result_path.exists()
    for dbfile in workspace.rglob("*.db"):
        with closing(mixed.ro(dbfile)) as db:
            assert db.execute("pragma integrity_check").fetchall()==[("ok",)]
            assert db.execute("pragma foreign_key_check").fetchall()==[]
    try: projection=mixed.projection_receipt(workspace,require_current=True,verify_current_rows=True)
    except ValueError as e: projection=dict(failure=str(e),observed=mixed.projection_receipt(workspace))
    result=dict(counts=counts,state=state,rows=len(rows),records=len(records),backlog=backlog,projection=projection,stages=stage_time,zip=digest(archive),inner=digest(root/"source.tar.xz"))
    assert not any(r[-2] in (mixed.DISPUTED_QUERY,mixed.CROWDED_FEEDBACK_QUERY) for r in rows.values())
    assert mixed.extended_status(workspace,"four-file",allow_unstarted=True)==(0,0,0)
    with closing(mixed.ro(mixed.semantic_path(workspace,"knowledge","four-file"))) as db:
        ((cand,),)=db.execute("SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
    with closing(mixed.ro(path)) as db:
        db.execute("BEGIN")
        ((tid,),)=db.execute("SELECT id FROM ci_thread").fetchall()
        try: mixed.verify_review(db,records,tid,cand,common_receipt["bootstrap"]["native_base"],generation,defer=cut is not None)
        except (AssertionError,ValueError) as ex:
            import traceback
            result["review_rejection"]=str(traceback.extract_tb(ex.__traceback__)[-1].line)
            print(result["review_rejection"])
        else: raise AssertionError("unexpected complete review")
    result.update(feedback=False,disputed=False)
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
out={}
for aid,scenario,san,sha in [[17591335274,"full-review",1,"0758e88fa9a95a264e1574826f0795b93ba6ecd5235a7b81244cada22d480536"],[17589927819,"deferred-review",0,"7e4361b3452a57dd8cb572cc9d1138e35c60fa566e56c69a222a6a521682652a"],[17589229943,"deferred-review",1,"b1513e0566f40473a314f9e9f87e2ff73cc411e395db4142c2ad8bdae859563f"],[17589144074,"full-review",0,"b53936cc065ff2d35e1291a6beb9019b79d855dd801df9eb619f867382ca74b6"]]:
    a=Path("raw/%d.zip"%aid)
    assert digest(a)==sha
    with tempfile.TemporaryDirectory() as t:
        out[aid]=read_archive(a,Path(t),"456c866ccb757fc092d8358fc755cb6fe313ce37",bool(san))
Path("results.json").write_text(json.dumps(out,indent=2))
