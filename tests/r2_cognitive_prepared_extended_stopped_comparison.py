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
from r2_cognitive_layout_fixture import load_manifest, projection_receipt
from r2_cognitive_projection_group_delivery_experiment import project_next, acknowledge_next


def ro(path):
    return sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)


root = Path(sys.argv[1]).resolve()
raw = (root / "original.zip").read_bytes()
assert hashlib.sha256(raw).hexdigest() == "4bbdc93172e502a233b9676190a5e4a08effb32f5385b214aa59d3fcddcd3b98"
with zipfile.ZipFile(io.BytesIO(raw)) as outer:
    assert outer.testzip() is None and outer.namelist() == ["matched.tar.xz"]
    inner = outer.read("matched.tar.xz")
assert hashlib.sha256(inner).hexdigest() == "431f9269f5164eb7540acc3783388004049c9ce7b795778b1b917cd7a0ba2759"
original = root / "matrix"
with tarfile.open(fileobj=io.BytesIO(inner)) as archive:
    archive.extractall(original, filter="data")
assert (original / "revision").read_text().strip() == "dcb6460cb7894a79bbb19d2edab9ea2eafd1a83b"
assert (original / "exit-status").read_text().strip() == "1"
seed = root / "recovered"
shutil.copytree(original / "matched/run/full-review/four-file/workspace", seed)
for journal in seed.rglob("*.db-journal"):
    with closing(sqlite3.connect(journal.with_name(journal.name[:-8]))) as owner:
        assert owner.execute("PRAGMA integrity_check").fetchall() == [("ok",)]

native = native_snapshot(seed)
assert len(native[0]) == 4230
before = projection_receipt(seed)
assert (before["acknowledged"], before["applied"], before["head"]) == (9507,9507,9508)
split = seed / "cognitive-prepared"
manifest = load_manifest(split)
with closing(sqlite3.connect(split / "episodic.db", isolation_level=None)) as source, closing(
        sqlite3.connect(split / "knowledge.db", isolation_level=None)) as knowledge:
    for db in (source, knowledge):
        db.executescript("PRAGMA foreign_keys=ON; PRAGMA recursive_triggers=ON;")
    group = project_next(source, knowledge, manifest)
    assert (group.first, group.last) == (9508,9508)
    middle = projection_receipt(seed)
    assert (middle["acknowledged"], middle["applied"], middle["head"]) == (9507,9508,9508)
    assert acknowledge_next(source, knowledge, manifest)
cut = projection_receipt(seed, require_current=True, verify_current_rows=True)
assert (cut["acknowledged"], cut["applied"], cut["head"]) == (9508,9508,9508)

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
            "measure-resume", "81", "16", "16", "8", "8", "8"]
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
        assert decision == (81,"7018a353e4a1bc66bb2913b09b27ce511eeaf1605ce857d77a52066b9ab1617a",2)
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
          "control": "dcb6460cb7894a79bbb19d2edab9ea2eafd1a83b", "candidate": "6e15339acbc0f2a03ca302bc5eb2b6d21e00655c",
          "start": cut, "terminal": expected, "observations": observations}
(root / "comparison.json").write_text(json.dumps(report, indent=2) + "\n")
