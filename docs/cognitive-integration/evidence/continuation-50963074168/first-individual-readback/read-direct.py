from contextlib import closing
from hashlib import file_digest
from pathlib import Path
import json
import shutil
import sqlite3
import subprocess
import sys
import tarfile
import tempfile
import zipfile

import r2_cognitive_mixed_adoption_matrix as matrix
from r2_cognitive_mixed_extended import semantic_path

def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()

def extract(archive, root):
    with zipfile.ZipFile(archive) as z:
        (inner,) = [name for name in z.namelist() if name.endswith(".tar.xz")]
        with z.open(inner) as src, (root / "source.tar.xz").open("xb") as dst:
            shutil.copyfileobj(src, dst)
    with tarfile.open(root / "source.tar.xz") as tf:
        tf.extractall(root, filter="data")

def stopped(workspace, layout):
    out = {}
    owners = {"workspace": ("ci_concept_reasoning", "ci_extended_assessment", "ci_extended_synthesis",
                           "ci_extended_deferred_v1", "ci_extended_decision_v1"),
              "knowledge": ("ci_extended_result_v1", "ci_extended_delivery_source_v1")}
    for role, tables in owners.items():
        path = semantic_path(workspace, role, layout)
        with closing(sqlite3.connect(path.absolute().as_uri() + "?mode=ro", uri=True)) as db:
            if db.execute("PRAGMA quick_check(1)").fetchall() != [("ok",)]:
                raise ValueError("stopped database integrity check failed")
            available = {row[0] for row in db.execute("SELECT name FROM sqlite_schema WHERE type='table'")}
            for table in tables:
                if table in available:
                    out[table] = db.execute("SELECT count(*) FROM " + table).fetchone()[0]
            if role == "workspace" and "ci_extended_decision_v1" in available:
                out["decision_states"] = db.execute("SELECT state FROM ci_extended_decision_v1 ORDER BY state").fetchall()
    if layout == "four-file":
        out["projection"] = matrix.projection_receipt(workspace, verify_current_rows=True)
    return out

def inspect(archive, root, revision):
    extract(archive, root)
    result = {"sha256": digest(archive), "exit": int((root / "exit-status").read_text())}
    if archive.stem.endswith("sqlite-profile"):
        log = root / "console.log"
        report = json.loads(log.read_text())
        assert report["candidate"] == revision
        body = report.get("result") or {}
        result.update(candidate=revision, console_sha256=digest(log), driver_exit=report["driver_exit_code"],
                      acceptance_errors=report["acceptance_errors"], execution=body.get("execution"),
                      comparison=body.get("comparison"), layouts=[])
        for trial in body.get("results", []):
            layout = trial["physical_layout"]
            observer = trial["drain_observer"]
            name = f"{layout}-{observer}" if trial["enabled"] else "disabled"
            if not trial["enabled"]:
                continue
            (restart_log,) = [path for path in root.rglob("restart.log") if path.parent.name == name]
            from r2_cognitive_sqlite_profile import summarize_sqlite_profiles
            profiles = summarize_sqlite_profiles(restart_log.read_text(errors="replace"), True)
            assert profiles == trial["sqlite_profiles"]
            derived = [role for role in profiles if role.startswith("derived-")]
            assert derived and all(profiles[role]["profile_totals"] is not None for role in derived)
            keys = ("vm_steps", "statements", "fullscan_steps", "elapsed_ns")
            totals = {key:sum(profiles[role]["profile_totals"][key] for role in derived) for key in keys}
            result["layouts"].append({"physical_layout":layout, "restart_log_sha256":digest(restart_log),
                "derived_totals":totals, "profiles":profiles, "scheduler":trial["scheduler"],
                "progress":trial.get("progress"), "closed_projection":trial.get("closed_projection"),
                "drained":trial["live_drain"]["complete_at_last_sample"]})
        assert len(result["layouts"]) == 3
        return result
    (journal,) = list(root.rglob("matrix.jsonl"))
    records = [json.loads(line) for line in journal.read_text().splitlines()]
    (scenario,) = records[0]["scenarios"]
    assert records[0]["revision"] == revision and records[0]["sanitize"] == archive.stem.endswith("-san")
    assert result["exit"] in (0, 1)
    assert records[-1]["status"] == ("passed" if result["exit"] == 0 else "failed")
    if result["exit"] == 0:
        report = json.loads((journal.parent / "matrix-result.json").read_text())
        matrix.verify_semantic_matrix_transcripts(journal.parent, report, revision, [scenario], records[0]["sanitize"])
        result["independent_matrix_verification"] = "verified"
    result.update(revision=revision, scenario=scenario, sanitize=records[0]["sanitize"],
                  matrix_log_sha256=digest(journal), cases={})
    for layout in matrix.LAYOUTS:
        (_started, terminal) = [r for r in records if r.get("scenario") == scenario and r.get("layout") == layout]
        assert _started["status"] == "started" and terminal["status"] in ("passed", "failed")
        trial_root = journal.parent / scenario / layout
        case = {"original_state": terminal["status"]}
        for p in sorted(trial_root.glob("phase-*.log")):
            case.setdefault("phase_log_sha256", {})[p.name] = digest(p)
        if terminal["status"] == "failed":
            case["reported_failure"] = terminal["message"].splitlines()[0]
            case["original_failure_message"] = terminal["message"]
        case["stopped"] = stopped(trial_root / "workspace", layout)
        if terminal["status"] == "passed":
            try:
                result_path = trial_root / "result.json"
                trial = json.loads(result_path.read_text())
                binary = trial_root / "r2-offline-conversation"
                assert trial["physical_layout"] == layout and trial["trial"] == layout and trial["enabled"] is True
                assert not binary.is_symlink() and binary.is_file() and digest(binary) == trial["binary_sha256"]
                matrix.verify_retained_native(trial_root, trial, 6, None)
                matrix.verify_trial_transcript(trial_root, trial, full_review=True,
                    defer_review=scenario=="deferred-review", malformed=False)
                case.update(independent_readback="verified", result_sha256=digest(result_path),
                            binary_sha256=digest(binary), foreground=len(trial["foreground_requests"]),
                            transcript_sha256=digest(trial_root / "model-transcript.json"))
            except Exception as error:
                case.update(independent_readback="failed", error=repr(error))
        result["cases"][layout] = case
    return result


def extract(archive, root):
    # Direct ZIP output from the unchanged original matrix. Keep original bytes.
    with zipfile.ZipFile(archive) as z:
        assert z.testzip() is None
        for info in z.infolist():
            path = Path(info.filename)
            assert not path.is_absolute() and ".." not in path.parts
            assert (info.external_attr >> 16) & 0o170000 != 0o120000
        z.extractall(root)

def inspect(archive, root, revision):
    extract(archive, root)
    journal = root / "run/individual.jsonl"
    records = [json.loads(line) for line in journal.read_text().splitlines()]
    start, terminal = records[0], records[-1]
    assert start["revision"] == revision and start["status"] == "started"
    assert (start["history"], start["turns"], start["interval"], start["wait_seconds"]) == (4096,32,.5,900)
    layout, scenario = start["layout"], start["scenario"]
    trial_root = journal.parent / scenario / layout
    exit_code = int((root / "exit-status").read_text())
    assert terminal["status"] == "failed" and exit_code == 1
    return {"sha256":digest(archive),"revision":revision,"layout":layout,"scenario":scenario,
            "sanitize":start["sanitize"],"exit":exit_code,"original_state":terminal["status"],
            "journal_sha256":digest(journal),"failure":terminal["message"].splitlines()[0],
            "stopped":stopped(trial_root/"workspace",layout)}

folder, prefix, revision, report = map(str,sys.argv[1:])
folder = Path(folder)
assert subprocess.check_output(["git", "-C", str(Path(matrix.__file__).parent), "rev-parse","HEAD"], text=True).strip() == revision
outputs={}
for archive in sorted(folder.glob(prefix + "-*.zip")):
    try:
        with tempfile.TemporaryDirectory(prefix="r2-retained-") as root:
            outputs[archive.stem] = inspect(archive, Path(root), revision)
    except Exception as error:
        outputs[archive.stem] = {"archive_sha256": digest(archive), "readback_error": repr(error)}
Path(report).write_text(json.dumps(outputs, indent=2, sort_keys=True) + "\n")

