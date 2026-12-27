"""Read the exact original deferred four-file cut and compare detached offer owners."""
from contextlib import closing
import hashlib
import io
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tarfile
import time
import zipfile

from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_layout_fixture import projection_receipt

root = Path(sys.argv[1]).resolve()
archive = (root / "deferred-original.zip").read_bytes()
assert hashlib.sha256(archive).hexdigest() == "82a4733797c46be4a4694ce349c0215aecec9ce57d49de1e9de082e5e5290e81"
with zipfile.ZipFile(io.BytesIO(archive)) as original:
    assert original.namelist() == ["matched.tar.xz"]
    inner = original.read("matched.tar.xz")
assert hashlib.sha256(inner).hexdigest() == "01a7be6fb8461db6218250392b1daf95c9ce19fe29b138c97502b79ad14b533b"
base = root / "matrix"
prefix = "matched/run/deferred-review/four-file/workspace"
with tarfile.open(fileobj=io.BytesIO(inner), mode="r:xz") as data:
    members = [m for m in data.getmembers() if m.name == "./revision" or m.name == "revision" or
               m.name == prefix or m.name.startswith(prefix + "/")]
    data.extractall(base, members=members, filter="data")
assert (base / "revision").read_text().strip() == "6dee734ed4380f763e4fb5da3f8b1b6ce6eefff7"
seed = base / prefix
for journal in seed.rglob("*.db-journal"):
    with closing(sqlite3.connect(journal.with_name(journal.name[:-8]))) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]

def ro(path):
    return sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)

native = native_snapshot(seed)
assert len(native[0]) == 4230
cut = projection_receipt(seed, require_current=True, verify_current_rows=True)
assert cut["head"] == cut["acknowledged"] == cut["applied"] == 12786
with closing(ro(seed / "cognitive-workspace.db")) as db:
    quota, = db.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta")
    (thread, version), = db.execute("SELECT thread,max(version) FROM ci_concept_checkpoint GROUP BY thread")
    assert db.execute("SELECT count(*) FROM ci_extended_decision_v1").fetchone() == (0,)
    assert db.execute("SELECT count(*) FROM ci_extended_assessment").fetchone() == (105,)
    assert db.execute("SELECT count(*) FROM ci_extended_synthesis").fetchone() == (27,)

runs = []
expected = None
for i, name in enumerate(("control","candidate","candidate","control")):
    ws = root / str(i)
    shutil.copytree(seed, ws)
    split = ws / "cognitive-prepared"
    start = time.monotonic_ns()
    child = subprocess.run([root / name, split / "split-projection.json", ws / "R2",
         ws / "cognitive-workspace.db", ws / "cognitive-queue.db", split / "episodic.db", split / "knowledge.db",
         "measure", str(thread), str(version), *map(str, quota)],
         capture_output=True, text=True, timeout=240)
    elapsed = time.monotonic_ns() - start
    assert child.returncode == 0, (name, child.returncode, child.stdout, child.stderr)
    visits, reservations = map(int, child.stderr.strip().splitlines()[-1].split())
    outcome = child.stdout.strip()
    assert 1 <= visits <= 250 and visits <= reservations <= 2 * visits
    assert native_snapshot(ws) == native
    assert projection_receipt(ws, require_current=True, verify_current_rows=True) == cut
    with closing(ro(ws / "cognitive-workspace.db")) as db:
        assert db.execute("SELECT count(*) FROM ci_extended_decision_v1").fetchone() == (0,)
        cursor = db.execute("SELECT visited,assessed,through_count FROM ci_extended_audit_cursor").fetchall()
        staged = db.execute("SELECT position FROM ci_extended_manifest_v1").fetchall()
        verified = db.execute("SELECT position,verified FROM ci_extended_verify_v1").fetchall()
    for path in ws.rglob("*.db"):
        with closing(ro(path)) as db:
            assert db.execute("PRAGMA quick_check").fetchall() == [("ok",)]
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
    selected = [outcome, cursor, staged, verified]
    if expected is None:
        expected = selected
    assert selected == expected, (selected, expected)
    item = {"source":name,"visits":visits,"reservations":reservations,"elapsed_ns":elapsed,"terminal":selected}
    runs.append(item)
    print(json.dumps(item), flush=True)
(root / "deferred-stage.json").write_text(json.dumps(runs, indent=2) + "\n")
