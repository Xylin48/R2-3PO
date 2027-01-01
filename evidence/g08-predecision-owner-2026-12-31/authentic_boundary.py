"""Inspect archived full/deferred predecision cuts; run owner from authentic donor."""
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
import zipfile
from r2_cognitive_layout_fixture import projection_receipt

def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def encode(value):
    return json.dumps(value, sort_keys=True, indent=2, default=bytes.hex)

def inventory(root):
    return {str(p.relative_to(root)): digest(p) for p in sorted(root.rglob("*")) if p.is_file()}

def db_ro(path):
    return sqlite3.connect(path.as_uri()+"?mode=ro",uri=True)

def boundary(work):
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        snapshot = {label: db.execute(query).fetchall() for label,query in {
            "counts":"SELECT start_version,count(*) FROM ci_extended_assessment GROUP BY start_version ORDER BY start_version",
            "synthesis":"SELECT start_version,count(*),max(through_count) FROM ci_extended_synthesis GROUP BY start_version",
            "audit":"SELECT visited,assessed,through_count FROM ci_extended_audit_cursor",
            "stage":"SELECT hex(id),position,hex(seal) FROM ci_extended_manifest_v1",
            "verify":"SELECT position,verified FROM ci_extended_verify_v1",
            "decisions":"SELECT receipt,state,hex(operation) FROM ci_extended_decision_v1",
            "checkpoint":"SELECT thread,max(version) FROM ci_concept_checkpoint GROUP BY thread",
        }.items()}
        receipt = [db.execute(query).fetchall() for query in (
            "SELECT * FROM ci_concept_reasoning ORDER BY id",
            "SELECT * FROM ci_concept_checkpoint ORDER BY thread,version",
            "SELECT * FROM ci_extended_assessment ORDER BY thread,start_version,ordinal",
            "SELECT * FROM ci_extended_synthesis ORDER BY thread,start_version,through_count",
            "SELECT * FROM ci_extended_frame_v1 ORDER BY manifest,position")]
        snapshot["protected_sha256"] = hashlib.sha256(encode(receipt).encode()).hexdigest()
        snapshot["quota"] = db.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
    snapshot["projection"] = projection_receipt(work,require_current=False,verify_current_rows=True)
    for path in sorted(work.rglob("*.db")):
        with closing(db_ro(path)) as db:
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
    return snapshot

def inspect(root, zip_path, scenario, expected_sha):
    assert digest(zip_path) == expected_sha
    with zipfile.ZipFile(zip_path) as archive:
        assert archive.testzip() is None
        assert archive.namelist() == ["matched.tar.xz"]
        content = archive.read("matched.tar.xz")
    inner = hashlib.sha256(content).hexdigest()
    base = f"matched/run/{scenario}-review/four-file/workspace"
    with tarfile.open(fileobj=io.BytesIO(content)) as archive:
        revision = archive.extractfile("revision").read().decode().strip()
        entries = [m for m in archive.getmembers() if m.name.startswith(base+"/")]
        assert entries
        archive.extractall(root, members=entries, filter="data")
    work = (root/base).resolve()
    output = boundary(work)
    output["inner_sha256"] = inner
    output["native_revision"] = revision
    return work, output

def replay(work, initial, binary, trial):
    trial.mkdir()
    native = work/"R2"
    assert (native/".r2-cognitive-set-v1").is_file()
    before = inventory(work)
    copy = trial/"workspace"
    shutil.copytree(work, copy)
    assert inventory(copy) == before
    source = copy/"cognitive-prepared"
    manifest = source/"split-projection.json"
    (thread,version), = initial["checkpoint"]
    quota = initial["quota"]
    args = [binary,manifest,copy/"R2",copy/"cognitive-workspace.db",copy/"cognitive-queue.db",
            source/"episodic.db",source/"knowledge.db","sequence",*map(str,(thread,version,*quota))]
    with (trial/"owner-units.txt").open("w") as out, (trial/"owner-scopes.txt").open("w") as err:
        run = subprocess.run(args,stdout=out,stderr=err,timeout=30)
    after = boundary(copy)
    units = [line.split(":") for line in (trial/"owner-units.txt").read_text().splitlines()]
    statuses = [int(row[1]) for row in units]
    report = dict(exit_status=run.returncode,after=after,statuses=statuses,
                  cpu_ns=sum(int(row[3]) for row in units),elapsed_ns=sum(int(row[2]) for row in units),
                  binary_sha256=digest(binary),entry_files=before)
    (trial/"result.json").write_text(encode(report)+"\n")
    assert run.returncode == 0
    assert initial["protected_sha256"] == after["protected_sha256"]
    assert initial["projection"] == after["projection"]
    assert inventory(work) == before
    assert initial["stage"] == after["stage"]
    assert after["verify"] == [(80,1)] and not after["decisions"]
    assert statuses == [2]*17 + [3]*3
    assert len({tuple(row[4:]) for row in units[-3:]}) == 1
    return report

def main():
    root,full,deferred,control,profile = (Path(p).resolve() for p in sys.argv[1:])
    evidence = root/"evidence"
    work, full_report = inspect(root/"full",full,"full",
        "5f5c5f83ed9c03a71eb74b7926763199192b9e4be9d53f08f5ca71702174f769")
    _, defer_report = inspect(root/"deferred",deferred,"deferred",
        "9bf3448b66d32ed0758af4e40f4bb3f3603646873a7d3d66314d3510836944d4")
    print(encode(dict(full=full_report,deferred=defer_report)),flush=True)
    (evidence/"archived-boundaries.json").write_text(encode(dict(full=full_report,deferred=defer_report))+"\n")
    assert full_report["inner_sha256"] == "6f5de260c1e0f0e782e1df116fb5bbbf0195d7b2e8b139105f95d989344bfb87"
    assert full_report["native_revision"] == "a72492f133f99255b5b9df787f64893957a266eb"
    assert full_report["verify"] == [(63,0)]
    assert full_report["projection"]["head"] == 9334 and full_report["projection"]["current_rows_verified"]
    assert not full_report["decisions"] and full_report["stage"][0][1] == 80
    results = []
    for index,binary in enumerate((control,profile,profile,control),1):
        results.append(replay(work,full_report,binary,evidence/f"full-donor-{index}"))
    assert len({r["after"]["protected_sha256"] for r in results}) == 1
    (evidence/"result.json").write_text(encode(results)+"\n")

if __name__ == "__main__":
    main()
