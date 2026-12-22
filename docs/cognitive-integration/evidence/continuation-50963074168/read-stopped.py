from collections import Counter
from contextlib import closing
from hashlib import file_digest
import json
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

def read_archive(archive, root, revision, scenario, layout, sanitize):
    with zipfile.ZipFile(archive) as z:
        assert z.testzip() is None
        for entry in z.infolist():
            relative=Path(entry.filename)
            assert not relative.is_absolute() and ".." not in relative.parts
            assert (entry.external_attr >> 16) & 0o170000 != 0o120000
        z.extractall(root)
    assert (root / "revision").read_text().strip() == revision
    exit_status = int((root / "exit-status").read_text())
    assert exit_status == 1
    console = (root / "console.log").read_text(errors="replace")
    assert "Traceback (most recent call last)" in console
    run = root / "run"
    started, terminal = map(json.loads, (run / "individual.jsonl").read_text().splitlines())
    assert (started["status"], started["revision"], started["layout"], started["scenario"],
            started["sanitize"], started["history"], started["turns"], started["interval"],
            started["wait_seconds"]) == ("started", revision, layout, scenario,
                                         sanitize, 4096, 32, .5, 900)
    assert terminal["status"] == "failed"
    trial = run / scenario / layout
    assert not (trial / "result.json").exists()
    common = run / "common-6"
    common_receipt = json_file(common / "common.json")
    common_workspace = common / "workspace"
    sealed={}
    for name in ("sealed","detached"):
        try:
            sealed[name]=matrix.audit.verify_snapshot_manifest(common/name)==common_receipt["manifest"]
        except FileNotFoundError as error:
            sealed[name]=repr(error)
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
    path = mixed.semantic_path(workspace, "workspace", layout)
    with closing(mixed.ro(path)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        counts = {table: db.execute("SELECT count(*) FROM " + table).fetchone()[0] for table in tables[:-2]}
    with closing(mixed.ro(mixed.semantic_path(workspace, "knowledge", layout))) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        counts.update({table:db.execute("SELECT count(*) FROM "+table).fetchone()[0] for table in tables[-2:]})
    with closing(mixed.ro(path)) as db:
        decisions = db.execute("SELECT state FROM ci_extended_decision_v1 ORDER BY state").fetchall()
        inventory = [r[0] for r in db.execute("SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name")]
        columns = {table: [r[1] for r in db.execute("PRAGMA table_info(" + table + ")")] for table in tables[:-2]}
    state = mixed.adoption_state(workspace, layout, allow_unstarted=True)
    projection=matrix.projection_receipt(workspace,verify_current_rows=True) if layout=="four-file" else None
    logs = {}
    for log in sorted(trial.glob("phase-*.log")):
        lines = log.read_text(errors="replace").splitlines()
        tags = Counter(m.group(1) for line in lines if (m := re.search(r"(R2_[A-Z_]+)", line)))
        selected = [(i,line[:800]) for i,line in enumerate(lines,1) if re.search(
            r"reasoning|synthesis|assessment|foreground|adoption|storage|sqlite|scheduler", line, re.I)]
        logs[log.name] = {"sha256":digest(log),"lines":len(lines),"trace_tags":dict(tags),
                          "first":selected[:10],"last":selected[-35:]}
    assert logs
    transcript = trial / "model-transcript.json"
    payload = json_file(transcript)
    records = payload.get("records", []) if isinstance(payload, dict) else payload
    from r2_cognitive_model_observation import transcript_receipt
    transport=transcript_receipt(transcript,records,transcript.read_bytes())
    matrix.read_model_transcript(trial,transport)
    timing={}
    for record in records:
        key=record["phase"]+"/"+record["stage"]
        elapsed=record["request_elapsed_ns"]
        item=timing.setdefault(key,{"first_ns":elapsed,"last_ns":elapsed,"requests":0})
        item["last_ns"]=elapsed
        item["requests"]+=1
    cut=trial/"deferred-before-restart.json"
    return {"artifact_sha256":digest(archive),"sealed_witnesses":sealed,"projection":projection,
            "terminal_failure":terminal["message"].splitlines()[0],
            "deferred_cut":json_file(cut) if cut.exists() else None,"trial_timing":timing,
            "revision":revision,"exit_status":exit_status,"failure_type":terminal["type"],
            "original_phase_one_predicate":"adoption_state == APPLIED and no appended or foreground backlog",
            "actual_adoption_state":state,"applied_state":mixed.APPLIED,
            "native_generation":generation.hex(),"native_events":len(rows),
            "seed_events":len(original_rows),"stopped_counts":counts,"decision_states":decisions,
            "database_tables":inventory,"owner_columns":columns,"logs":logs,
            "console_sha256":digest(root/"console.log"),"wrapper_sha256":digest(root/"execute-individual.py"),
            "binary_sha256":digest(trial/"r2-offline-conversation"),
            "transcript_sha256":digest(transcript),"transcript_records":len(records),
            "transport":transport}

base, revision = Path(sys.argv[1]), sys.argv[2]
assert subprocess.check_output(["git","-C",str(Path(matrix.__file__).parent),
                                "rev-parse","HEAD"],text=True).strip() == revision
output = {}
for archive in sorted((base/"raw").glob("*.zip")):
    label,placement,mode=archive.stem.split("-")
    scenario=label+"-review"
    layout=placement+"-file"
    with tempfile.TemporaryDirectory() as temp:
        output[archive.stem]=read_archive(archive,Path(temp),revision,scenario,layout,mode=="san")
assert len(output)==8
(base/"readback.json").write_text(json.dumps(output,indent=2,sort_keys=True)+"\n")
