"""Read the terminal owners of the latest original G08 qualification archives."""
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


ROOT = Path("docs/cognitive-integration/evidence/continuation-g08-earlier-reasoning-matrices/raw")
PINS = {
    "full": (18011299775, "563b0c9a39670732a50dbb17f307e910715e74af78f7127cbd17203128d40104",
             "5bf8932d21113df33331e3ef48a0ce4b780884a9ad9346dfee99fd652e5b481e",
             "64adc3a056ea87445b81c02b06b4899c7a3501bf"),
    "deferred": (18013936659, "58b39dbfc016c8c03d7c5ea9b5efb73da0b191a5a51c26a416eac65138df5cee",
                 "d9016ccb504d053b469262f46648a5d06c9719919277cbc33c5aa3607ae0bb78",
                 "c1a39a3d763008c0e4b0d61da5e7831fc865f23e"),
}
report = {}
for scenario, (artifact, zip_hash, inner, source) in PINS.items():
    path = ROOT / f"original-{scenario}-review-san-independent-readback"
    readback = json.loads((path / f"{artifact}-readback.json").read_text())
    assert readback["exit"] == 1 and not readback["matched"] and readback["inner"] == inner
    layout = readback["layouts"]["four-file"]
    assert layout["rows"] == 4230 and layout["status"] == "failed"
    assert layout["projection"]["current_rows_verified"]
    result = inspect(scenario, (artifact, zip_hash, inner), ROOT, source)
    result["independent_counts"] = layout["counts"]
    result["independent_projection"] = layout["projection"]
    report[scenario] = result
    for path, items in result["native_stopped_owners"].items():
        stages = {k:v for k,v in items.items() if (
            any(x in k for x in ("audit", "manifest", "stage", "decision")) and v["rows"])}
        if stages:
            print(scenario, path, json.dumps(stages, sort_keys=True))
Path(sys.argv[1]).write_text(json.dumps(report, indent=2, sort_keys=True)+"\n")
