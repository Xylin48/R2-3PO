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
    assert exit_status in (0, 1)
    console = (root / "console.log").read_text(errors="replace")
    if exit_status: assert "Traceback (most recent call last)" in console
    run = root / "run"
    started, terminal = map(json.loads, (run / "individual.jsonl").read_text().splitlines())
    assert (started["status"], started["revision"], started["layout"], started["scenario"],
            started["sanitize"], started["history"], started["turns"], started["interval"],
            started["wait_seconds"]) == ("started", revision, "one-file", "full-review",
                                         sanitize, 4096, 32, .5, 900)
    assert terminal["status"] == ("failed" if exit_status else "passed")
    trial = run / "full-review" / "one-file"
    result_path=trial/"result.json"
    accepted=None
    if not exit_status:
        assert terminal["revision"] == revision and terminal["layout"] == "one-file"
        result=json_file(result_path)
        binary=trial/"r2-offline-conversation"
        assert binary.is_file() and not binary.is_symlink() and digest(binary)==result["binary_sha256"]
        matrix.verify_retained_native(trial,result,6,None)
        matrix.verify_trial_transcript(trial,result,full_review=True,defer_review=False,malformed=False)
        assert result["enabled"] is True and result["trial"]==result["physical_layout"]=="one-file"
        assert matrix.valid_reasoning_observation(result["model_observation"],strict=True)
        assert matrix.valid_semantic_backlog(result["semantic_backlog"],"one-file",True)
        assert tuple(result["terminal"]) == (matrix.APPLIED,1,53)
        recall=result["foreground_recall_receipt"]
        feedback=result["feedback_revision_receipt"]
        disputed=result["disputed_followup"]
        assert (recall["candidate"],recall["result"])==(disputed["candidate"],disputed["result"])
        assert feedback["event"]==recall["event"]!=disputed["event"]
        review=result["full_host_review"]
        assert review.get("retry") is None and (review["assessments"],review["synthesis_pages"])==(53,27)
        assert len(review["roots"])==53 and len(review["synthesis_ranges"])==27
        assert review["candidate"]==recall["candidate"]
        assert matrix.has_completed_review_offer(result["model_observation"],review["candidate"],53,deferred=False)
        assert not result["progress"]["cohorts"]["foreground"]["remaining"]
        accepted={"result_sha256":digest(result_path),"terminal":result["terminal"],
                  "candidate":recall["candidate"],"result":recall["result"],
                  "foreground_receipts":len(result["foreground_requests"])}
    else:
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
    mixed.require_complete_archive(archive_receipt, rows, "independent-stopped-one-file")
    mixed.preserve_conversation_receipt(common_receipt["native_conversations"],
                                       archive_receipt, "independent-stopped-one-file")
    mixed.preserve_history(mixed.native_owner_history(common_workspace),
                          mixed.native_owner_history(workspace), "independent-stopped-one-file")
    tables = ("ci_concept_reasoning", "ci_extended_assessment", "ci_extended_synthesis",
              "ci_extended_deferred_v1", "ci_extended_decision_v1", "ci_extended_result_v1",
              "ci_extended_delivery_source_v1")
    path = mixed.semantic_path(workspace, "workspace", "one-file")
    assert path == mixed.semantic_path(workspace, "knowledge", "one-file")
    with closing(mixed.ro(path)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        counts = {table: db.execute("SELECT count(*) FROM " + table).fetchone()[0] for table in tables}
        decisions = db.execute("SELECT state FROM ci_extended_decision_v1 ORDER BY state").fetchall()
        inventory = [r[0] for r in db.execute("SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name")]
        columns = {table: [r[1] for r in db.execute("PRAGMA table_info(" + table + ")")] for table in tables}
    state = mixed.adoption_state(workspace, "one-file", allow_unstarted=True)
    logs = {}
    for log in sorted(trial.glob("phase-*.log")):
        lines = log.read_text(errors="replace").splitlines()
        tags = Counter(m.group(1) for line in lines if (m := re.search(r"(R2_[A-Z_]+)", line)))
        selected = [(i,line[:800]) for i,line in enumerate(lines,1) if re.search(
            r"reasoning|synthesis|assessment|foreground|adoption|storage|sqlite|scheduler", line, re.I)]
        logs[log.name] = {"sha256":digest(log),"lines":len(lines),"trace_tags":dict(tags),
                          "first":selected[:10],"last":selected[-35:]}
    assert sorted(logs) == ["phase-0.log","phase-1.log"]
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
    backlog=mixed.progress(workspace,cohorts,single_layout=True)
    record_fields=sorted(records[0]) if records else []
    return {"artifact_sha256":digest(archive),"inner_sha256":digest(root/"source.tar.xz"),
            "revision":revision,"exit_status":exit_status,"failure_type":terminal.get("type"),"failure_summary":terminal.get("message","").splitlines()[:1],"verified_individual_pass":accepted,
            "original_phase_one_predicate":"adoption_state == APPLIED and no appended or foreground backlog",
            "actual_adoption_state":state,"applied_state":mixed.APPLIED,
            "native_generation":generation.hex(),"native_events":len(rows),
            "seed_events":len(original_rows),"stopped_counts":counts,"decision_states":decisions,
            "database_tables":inventory,"owner_columns":columns,"logs":logs,
            "console_sha256":digest(root/"console.log"),"wrapper_sha256":digest(root/"execute-individual.py"),
            "binary_sha256":digest(trial/"r2-offline-conversation"),
            "transcript_sha256":digest(transcript),"transcript_records":len(records),
            "transcript_fields":record_fields,"transport":transport,
            "stage_time":stage_time,"backlog":backlog}

base, revision = Path(sys.argv[1]), sys.argv[2]
assert subprocess.check_output(["git","-C",str(Path(matrix.__file__).parent),
                                "rev-parse","HEAD"],text=True).strip() == revision
output = {}
for mode in ("ordinary",):
    with tempfile.TemporaryDirectory() as temp:
        output[mode] = read_archive(base/"raw"/(mode+".zip"),Path(temp),revision,mode=="san")
output["origin"]={"run":51091905019,"job":157766818158,"artifact":int(os.environ["R2_WITNESS_ARTIFACT"]),
                  "job_result":os.environ["R2_WITNESS_JOB_RESULT"]}
assert (output["ordinary"]["exit_status"]==0) == (output["origin"]["job_result"]=="success")
(base/"readback.json").write_text(json.dumps(output,indent=2,sort_keys=True)+"\n")
