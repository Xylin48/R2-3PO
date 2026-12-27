"""Read the exact stopped owners and retained scheduler evidence of both G08 timeouts."""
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
        return tables

def inspect(scenario, pin):
    artifact, zip_hash, tar_hash = pin
    outer = ROOT / f"original-{scenario}-review-san-independent-readback" / "raw" / f"{artifact}.zip"
    raw = outer.read_bytes()
    assert hashlib.sha256(raw).hexdigest() == zip_hash
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        assert archive.namelist() == ["matched.tar.xz"]
        matched = archive.read("matched.tar.xz")
    assert hashlib.sha256(matched).hexdigest() == tar_hash
    prefix = f"matched/run/{scenario}-review/four-file/"
    with tarfile.open(fileobj=io.BytesIO(matched), mode="r:xz") as data, tempfile.TemporaryDirectory() as tmp:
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

out = {scenario: inspect(scenario, pin) for scenario, pin in PINS.items()}
Path(sys.argv[1]).write_text(json.dumps(out, sort_keys=True, indent=2) + "\n")
for name, z in out.items():
    print(name, len(z["native_stopped_owners"]), sorted(z["original_scheduler_logs"]))
