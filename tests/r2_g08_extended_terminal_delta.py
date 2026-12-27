"""Compare original G08 cuts to the exact integrated extended-owner reruns."""
import hashlib
import io
import json
from pathlib import Path
import re
import sqlite3
import sys
import tarfile
import tempfile
import zipfile

ROOT = Path("docs/cognitive-integration/evidence/continuation-g08-prepared-owner-matrices/raw")
PINS = {
    "full": (17963126763, "1421ba39edb2a8d79e23feac81fd8da50143666e826a8fb6110ca9e9f2e33225",
             "3e8f92df21c8008622479165848ec79d5fb0ccd99695bdeff436a9264e978082"),
    "deferred": (17963376537, "82a4733797c46be4a4694ce349c0215aecec9ce57d49de1e9de082e5e5290e81",
                 "01a7be6fb8461db6218250392b1daf95c9ce19fe29b138c97502b79ad14b533b"),
}
DB_NAME = re.compile(r"\.db(?:-(?:wal|shm|journal))?$")
LOG_LINES = re.compile(r"Scheduler|Extended|defer|checkpoint|reasoning preparation|recovery", re.I)
TABLE = re.compile(r"ci_(?:extended|stage|concept_selection|prepared_extended)[A-Za-z0-9_]*")
CLOCK = re.compile(r"[A-Za-z0-9_]*(?:time|_at|timestamp|epoch|created|updated|sequence|position)[A-Za-z0-9_]*")

def read_db(path):
    with sqlite3.connect(path.as_uri() + "?mode=ro", uri=True) as db:
        assert db.execute("PRAGMA quick_check").fetchall() == [("ok",)], path
        assert db.execute("PRAGMA foreign_key_check").fetchall() == [], path
        tables = {}
        for name, in db.execute("SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name"):
            if not TABLE.fullmatch(name):
                continue
            count, = db.execute(f'SELECT count(*) FROM "{name}"').fetchone()
            cols = [row[1] for row in db.execute(f'PRAGMA table_info("{name}")')]
            bounds = {}
            for col in cols:
                if CLOCK.fullmatch(col):
                    low, high, values = db.execute(
                        f'SELECT min("{col}"), max("{col}"), count(*) FROM "{name}" '
                        f'WHERE typeof("{col}") = \'integer\'').fetchone()
                    if values:
                        bounds[col] = [low, high, values]
            tables[name] = {"rows": count, "original_integer_bounds": bounds}
        if path.name == "cognitive-workspace.db":
            queries = {
                "sessions": "SELECT thread,start_version,total FROM ci_extended_session ORDER BY thread,start_version",
                "assessment": "SELECT thread,start_version,count(*),min(ordinal),max(ordinal),min(version),max(version) FROM ci_extended_assessment GROUP BY thread,start_version ORDER BY thread,start_version",
                "defer": "SELECT thread,fence,ordinal,version,receipt FROM ci_extended_deferred_v1 ORDER BY thread,version",
                "retry": "SELECT thread,basis_fence,version,receipt,prior_start,prior_done,prior_deferred FROM ci_extended_retry_v1 ORDER BY thread,version",
                "roots": "SELECT thread,lane,epoch,observed,checked FROM ci_extended_root_cursor_v1 ORDER BY thread,lane",
                "progress": "SELECT thread,epoch,version,gaps,deferred,deferred_after,traversed_after FROM ci_extended_progress_cache_v1 ORDER BY thread",
                "rank": "SELECT thread,after_ref,roots FROM ci_extended_rank_cursor_v1 ORDER BY thread",
            }
            tables["selected_review_rows"] = {label: db.execute(sql).fetchall()
                                                for label, sql in queries.items() if label not in {"progress","rank"} or db.execute("SELECT 1 FROM sqlite_schema WHERE name=?", ({"progress":"ci_extended_progress_cache_v1","rank":"ci_extended_rank_cursor_v1"}[label],)).fetchone()}
        return tables

def inspect(scenario, pin, root, source):
    artifact, zip_hash, tar_hash = pin
    outer = root / f"original-{scenario}-review-san-independent-readback" / "raw" / f"{artifact}.zip"
    raw = outer.read_bytes()
    assert hashlib.sha256(raw).hexdigest() == zip_hash
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        assert archive.namelist() == ["matched.tar.xz"]
        matched = archive.read("matched.tar.xz")
    assert hashlib.sha256(matched).hexdigest() == tar_hash
    prefix = f"matched/run/{scenario}-review/four-file/"
    with tarfile.open(fileobj=io.BytesIO(matched), mode="r:xz") as data, tempfile.TemporaryDirectory() as tmp:
        assert data.extractfile("revision").read().decode().strip() == source
        path = Path(tmp).resolve()
        entries = [m for m in data.getmembers() if m.isfile() and m.name.startswith(prefix)]
        databases = [m for m in entries if "/workspace/" in m.name and DB_NAME.search(m.name)]
        assert databases
        data.extractall(path, members=databases, filter="data")
        owners = {m.name.removeprefix(prefix): read_db(path / m.name) for m in databases if m.name.endswith(".db")}
        assert len(owners) == 9
        logs = {}
        for m in entries:
            if "/" in m.name.removeprefix(prefix) or not m.name.endswith(".log"):
                continue
            assert m.size < 16 * 1024 * 1024
            with data.extractfile(m) as f:
                lines = f.read().decode(errors="replace").splitlines()
            matches = [{"line": i, "text": line} for i, line in enumerate(lines, 1) if LOG_LINES.search(line)]
            logs[m.name.removeprefix(prefix)] = {"total": len(lines), "matched": len(matches),
                                                   "first": matches[:8], "last": matches[-100:]}
    return {"artifact": artifact, "zip": zip_hash, "inner": tar_hash,
            "native_stopped_owners": owners, "original_scheduler_logs": logs}

SCOPES = {
    "full": ("cbcd6a87578ccdd6708da38e533561fc47682d44", "f1c484e599cc0ecd312db2026e3d40c6627a2fa9",
             52174652805, 161337654730),
    "deferred": ("6dee734ed4380f763e4fb5da3f8b1b6ce6eefff7", "fac5bc9a55024bba014a1bd46404b617831bee88",
                 52174656502, 161337666320),
}

def json_file(path):
    return json.loads(path.read_text())

def compact(scenario, root, source, expected_run=None):
    folder = root / f"original-{scenario}-review-san-independent-readback"
    matrix = json_file(folder / "original-matrix.json")
    assert matrix["scenario"] == f"{scenario}-review"
    assert matrix["source"] == source and matrix["san"] is True
    job = json_file(folder / "original-job.json")
    assert job["status"] == "completed"
    if expected_run:
        assert (job["run_id"], job["id"]) == expected_run
    pin = matrix["id"], matrix["sha"], matrix["inner"]
    if expected_run is None:
        assert pin == PINS[scenario]
    art, = [row for row in json_file(folder / "artifacts.json")["artifacts"] if row["id"] == pin[0]]
    assert art["digest"] == "sha256:" + pin[1] and art["size_in_bytes"] == matrix["size"]
    readback = json_file(folder / f"{pin[0]}-readback.json")
    assert readback["exit"] == matrix["exit"] and readback["inner"] == pin[2]
    assert sorted(readback["layouts"]) == ["four-file", "one-file", "three-file"]
    four = readback["layouts"]["four-file"]
    assert four["sanitized"] is True
    cut = inspect(scenario, pin, root, source)
    owners = cut.pop("native_stopped_owners")
    work = owners["workspace/cognitive-workspace.db"]
    index = owners["workspace/cognitive-prepared/knowledge.db"]

    def forward(owner, table):
        item = owner.get(table, {})
        return {"rows": item.get("rows", 0), "position": item.get("original_integer_bounds", {}).get("position")}

    return {"run": job["run_id"], "job": job["id"], "revision": source, "independent_matrix_exit": readback["exit"],
            "matched": readback["matched"],
            "layout_status": {name: value["status"] for name, value in readback["layouts"].items()},
            "four_file": {key: four.get(key) for key in ("status", "actual", "audit", "counts", "projection",
                "review_rejection", "review_complete", "stages", "state", "rows", "failure", "feedback")},
            "workspace_review": work["selected_review_rows"],
            "workspace_frames": forward(work, "ci_extended_frame_v1"),
            "workspace_verified": forward(work, "ci_extended_verify_v1"),
            "knowledge_frames": forward(index, "ci_extended_frame_v1"),
            "knowledge_verified": forward(index, "ci_extended_verify_v1"),
            "exact_artifact": cut["artifact"], "exact_sha256": cut["zip"],
            "original_scheduler_logs": cut["original_scheduler_logs"]}

def main():
    baseline = Path(sys.argv[1])
    latest = Path(sys.argv[2]) if sys.argv[2] != "-" else None
    out = {}
    for scenario, (previous, source, run_id, job_id) in SCOPES.items():
        before = compact(scenario, baseline, previous)
        if latest is None:
            assert before["independent_matrix_exit"] == 1 and not before["matched"]
            assert before["layout_status"] == {"four-file": "failed", "one-file": "passed", "three-file": "passed"}
            assert before["knowledge_verified"]["position"] == ([33,33,1] if scenario == "full" else None)
            print(scenario, "authenticated baseline and original stopped cursor")
            continue
        after = compact(scenario, latest, source, (run_id, job_id))
        b, a = before["four_file"], after["four_file"]
        keys = ("ci_extended_assessment", "ci_extended_synthesis", "ci_extended_decision_v1",
                "ci_extended_deferred_v1", "ci_extended_result_v1", "ci_extended_delivery_source_v1")
        counts = {key: [b["counts"][key], a["counts"][key]] for key in keys}
        out[scenario] = {"previous": before, "rerun": after, "four_file_count_comparison": counts}
        print(json.dumps({"scenario": scenario, "layouts": after["layout_status"], "matched": after["matched"],
                          "actual": a["actual"], "counts": counts, "knowledge_verified": after["knowledge_verified"]}))
    if latest is not None:
        Path(sys.argv[3]).write_text(json.dumps(out, indent=2, sort_keys=True) + "\n")

if __name__ == "__main__":
    main()
