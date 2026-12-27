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


def ro(path):
    return sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)


root = Path(sys.argv[1]).resolve()
raw = (root / "original.zip").read_bytes()
assert hashlib.sha256(raw).hexdigest() == "1421ba39edb2a8d79e23feac81fd8da50143666e826a8fb6110ca9e9f2e33225"
with zipfile.ZipFile(io.BytesIO(raw)) as outer:
    assert outer.testzip() is None and outer.namelist() == ["matched.tar.xz"]
    inner = outer.read("matched.tar.xz")
assert hashlib.sha256(inner).hexdigest() == "3e8f92df21c8008622479165848ec79d5fb0ccd99695bdeff436a9264e978082"
original = root / "matrix"
with tarfile.open(fileobj=io.BytesIO(inner)) as archive:
    archive.extractall(original, filter="data")
assert (original / "revision").read_text().strip() == "cbcd6a87578ccdd6708da38e533561fc47682d44"
assert (original / "exit-status").read_text().strip() == "1"
seed = root / "recovered"
shutil.copytree(original / "matched/run/full-review/four-file/workspace", seed)
for journal in seed.rglob("*.db-journal"):
    with closing(sqlite3.connect(journal.with_name(journal.name[:-8]))) as owner:
        assert owner.execute("PRAGMA integrity_check").fetchall() == [("ok",)]

native = native_snapshot(seed)
assert len(native[0]) == 4230
cut = projection_receipt(seed, require_current=True, verify_current_rows=True)
assert (cut["acknowledged"], cut["applied"], cut["head"]) == (9545,9545,9545)
with closing(ro(seed / "cognitive-workspace.db")) as db:
    initial, = db.execute("SELECT receipt,lower(hex(seal)),state FROM ci_extended_decision_v1")
    assert initial[2] == 1
    quota, = db.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta")
with closing(ro(seed / "cognitive-prepared/knowledge.db")) as db:
    assert db.execute("SELECT position FROM ci_extended_verify_v1").fetchall() == [(33,)]
    assert db.execute("SELECT position FROM ci_extended_manifest_v1").fetchall() == [(80,)]

observations = []
expected = None
for slot, label in enumerate(("control", "candidate", "candidate", "control"), 1):
    workspace = root / f"sample-{slot}"
    shutil.copytree(seed, workspace)
    index = workspace / "cognitive-prepared"
    binary = root / label
    args = [binary, index / "split-projection.json", workspace / "R2",
            workspace / "cognitive-workspace.db", workspace / "cognitive-queue.db",
            index / "episodic.db", index / "knowledge.db", workspace / "R2/r2_memory.db",
            "measure-resume", str(initial[0]), *map(str, quota)]
    with (root / f"sample-{slot}.log").open("w") as output:
        start = time.monotonic_ns()
        process = subprocess.run(args, stdout=output, stderr=subprocess.STDOUT, timeout=180, check=True)
        elapsed = time.monotonic_ns() - start
    assert process.returncode == 0
    counters = tuple(map(int, (root / f"sample-{slot}.log").read_text().strip().split(":")))
    assert len(counters) == 5 and counters[0] > 0
    assert native_snapshot(workspace) == native
    with closing(ro(workspace / "cognitive-workspace.db")) as db:
        decision, = db.execute("SELECT receipt,lower(hex(seal)),state FROM ci_extended_decision_v1")
        assert decision == (*initial[:2], 2)
    with closing(ro(index / "knowledge.db")) as db:
        result, = db.execute("SELECT id,candidate,hex(manifest),hex(seal) FROM ci_extended_result_v1")
        frame_table, = {row[2] for row in db.execute("PRAGMA foreign_key_list(ci_extended_delivery_source_v1)")}
        assert frame_table in ("ci_extended_frame_v1", "r2i_ci_extended_frame_v1")
        receipts = db.execute(f"SELECT f.position,f.native_id,hex(f.generation),f.owner,s.revision,hex(s.digest) "
                              f"FROM ci_extended_delivery_source_v1 s JOIN {frame_table} f USING(manifest,position) "
                              "WHERE f.kind=1 ORDER BY f.position").fetchall()
        assert len(receipts) == 53 and len({row[1] for row in receipts}) == 53
        for _, event, generation, role, revision, digest in receipts:
            assert event in native[0] and generation.lower() == native[1].hex() and role == 2
            assert db.execute(
                "SELECT revision,hex(digest) FROM ci_source_revision WHERE generation=? AND owner=? AND native_id=?",
                (bytes.fromhex(generation), role, event)).fetchall() == [(revision, digest)]
    files = 0
    for database in sorted(workspace.rglob("*.db")):
        with closing(ro(database)) as db:
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)], database
            assert db.execute("PRAGMA foreign_key_check").fetchall() == [], database
        files += 1
    terminal = {"owner_counters": counters, "decision": decision, "result": result, "delivery_receipts": receipts,
                "native_rows": len(native[0]), "integrity_checks": files,
                "projection": projection_receipt(workspace, require_current=True, verify_current_rows=True)}
    if expected is None:
        expected = terminal
    assert terminal == expected
    with binary.open("rb") as handle:
        binary_hash = hashlib.file_digest(handle, "sha256").hexdigest()
    observations.append({"scope": label, "elapsed_ns": elapsed, "owner_counters": counters,
                         "binary_sha256": binary_hash})
    print(json.dumps(observations[-1]), flush=True)

report = {"scope": "detached stopped-copy native owner service; no scheduler pacing or formal gate credit",
          "control": "6e15339acbc0f2a03ca302bc5eb2b6d21e00655c", "candidate": "9ae4dafa3ab0751b122dc18b6c7ca794562d895b",
          "start": cut, "terminal": expected, "observations": observations}
(root / "comparison.json").write_text(json.dumps(report, indent=2) + "\n")
