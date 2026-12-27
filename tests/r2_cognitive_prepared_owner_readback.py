"""Independently reopen the stopped V40 owner profiles and their native cohorts."""
from contextlib import closing
import hashlib
import io
import json
from pathlib import Path
import re
import sqlite3
import sys
import tarfile
import zipfile

from r2_cognitive_layout_fixture import projection_receipt
from r2_cognitive_native_conversation_receipt import native_conversation_receipt
from r2_cognitive_workload_progress import progress
from r2_cognitive_workload_scenarios import HISTORICAL

SOURCES = {"control": "6773acfedebf25a64ce43ec0fa35838df887448f", "candidate": "e7d26cb45b8009a4bdf4c9e616ef27884fa46fd4"}
PHASES = {0: "cut", 1: "workspace_delivery", 2: "consolidation"}


def fields(line):
    return {key: int(value) for key, value in re.findall(r"([a-z_]+)=(\d+)", line)}


def shutdown(log):
    scheduler = None
    result = []
    for line in log.read_text(errors="replace").splitlines():
        if line.startswith("[R2 Prepared Scheduler]"):
            scheduler = fields(line)
        elif line.startswith("[R2 Admission Service]"):
            assert scheduler, log
            result.append({"file": log.name, "scheduler": scheduler, "service": fields(line), "lanes": {}, "maintenance": {}})
            scheduler = None
        elif line.startswith("[R2 Admission Lane]"):
            row = fields(line)
            lane = row.pop("lane")
            assert lane not in result[-1]["lanes"]
            result[-1]["lanes"][lane] = row
        elif line.startswith("[R2 Admission Maintenance]"):
            row = fields(line)
            part = PHASES[row.pop("part")]
            assert part not in result[-1]["maintenance"]
            result[-1]["maintenance"][part] = row
    for report in result:
        lanes = report["lanes"]
        parts = report["maintenance"]
        assert set(parts) == set(PHASES.values())
        assert sum(row["visits"] for row in lanes.values()) == report["scheduler"]["units"]
        assert all(row["max_ns"] <= row["dispatch_ns"] for row in (*parts.values(), *lanes.values()))
        assert sum(row["dispatch_ns"] for row in parts.values()) <= lanes.get(1, {}).get("dispatch_ns", 0)
    return result


def history(workspace, count):
    pairs = {HISTORICAL.get(i, (f"Mixed workload historical observation {i:08d}.", "Recorded observation."))
             for i in range(count)}
    assert len(pairs) == count
    native = workspace / "R2" / "r2_memory.db"
    with closing(sqlite3.connect(native.as_uri() + "?mode=ro", uri=True)) as db:
        rows = db.execute(
            "SELECT e.id,c.user_text,c.assistant_text FROM r2_log_events e "
            "JOIN r2_log_conversations c ON c.event_id=e.id WHERE e.summary='mixed workload fixture' "
            "AND e.category='conversation' AND e.event_type='conversation_turn' "
            "AND e.monotonic_ms=1 AND e.source='r2_talk'").fetchall()
    selected = [(event, (user, reply)) for event, user, reply in rows if (user, reply) in pairs]
    assert len(selected) == count and {pair for _, pair in selected} == pairs
    return {event for event, _ in selected}


def inspect(scope, root):
    saved = root / "retained" / f"{scope}.zip"
    with zipfile.ZipFile(saved) as zipped:
        assert zipped.testzip() is None
        assert zipped.namelist() == ["prepared-owner-v40.tar.xz"]
        packed = zipped.read("prepared-owner-v40.tar.xz")
    trial = root / scope
    trial.mkdir()
    with tarfile.open(fileobj=io.BytesIO(packed), mode="r:xz") as archive:
        archive.extractall(trial, filter="data")
    assert (trial / "candidate").read_text().strip() == SOURCES[scope]
    exit_status = int((trial / "exit-status").read_text())
    progress_file, = (trial / "run").rglob("workload-progress.json")
    whole = json.loads(progress_file.read_text())
    four, = [row for row in whole["results"] if row["physical_layout"] == "four-file"]
    assert sorted(row["physical_layout"] for row in whole["results"]) == ["disabled", "four-file", "one-file", "three-file"]
    folder = progress_file.parent / "1" / "four-file-endpoints"
    checkpoints = shutdown(folder / "trial.log") + shutdown(folder / "restart.log")
    assert len(checkpoints) == 2 and checkpoints[-1]["scheduler"]["units"] > 0
    manifest, = folder.rglob("cognitive-prepared/split-projection.json")
    workspace = manifest.parent.parent
    config = dict(whole["configuration"])
    config.pop("output_dir", None)
    assert config["history"] == 4096 and config["turns"] == 32
    assert config["context"] == 8192 and config["drain_seconds"] == 180
    ids = history(workspace, config["history"])
    actual = progress(workspace, {"historical": ids}, prepared_layout=True)["cohorts"]["historical"]
    recorded = four["final_progress"]["cohorts"]["historical"]
    assert actual == recorded
    receipts = native_conversation_receipt(workspace)
    assert receipts == four["native_conversations"]
    projection = projection_receipt(workspace, verify_current_rows=True)
    bound = four["closed_projection"]
    assert all(bound[key] == value for key, value in projection.items())
    integrity_count = 0
    for path in sorted(workspace.rglob("*.db")):
        with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)], path
            assert db.execute("PRAGMA foreign_key_check").fetchall() == [], path
        integrity_count += 1
    return {"source": SOURCES[scope], "exit_status": exit_status, "configuration": config,
            "inner_sha256": hashlib.sha256(packed).hexdigest(), "native_turns": len(receipts["records"]),
            "closed_projection": projection, "integrity_checks": integrity_count, "shutdown": checkpoints,
            "historical_live_ack": four["live_drain"]["cohorts"]["historical"]["last_acknowledged"],
            "historical_stopped": actual, "drained": four["drained"], "live_drained": four["drained_at_last_live_sample"]}


if __name__ == "__main__":
    root = Path(sys.argv[1]).resolve()
    matched = {scope: inspect(scope, root) for scope in SOURCES}
    assert matched["control"]["configuration"] == matched["candidate"]["configuration"]
    report = json.dumps(matched, sort_keys=True, indent=2) + "\n"
    (root / "retained" / "independent-owner-comparison.json").write_text(report)
    print(report, end="")
