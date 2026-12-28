"""Alternate exact protected preflight binaries on the same archived native stages."""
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
from contextlib import closing

from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_layout_fixture import projection_receipt

ROOT = Path(sys.argv[1]).resolve()
CUTS = {
    "full": ("049b0064f47e38636182ce20a97c3c3f3cff6f64ff6451aaea5db6f425ab384f", "f1c484e599cc0ecd312db2026e3d40c6627a2fa9", 7173),
    "deferred": ("52df872f3e73feb8b3a951ed0b4f5704e089010b5ee359898f191f4322f9b9eb", "fac5bc9a55024bba014a1bd46404b617831bee88", 8722),
}

def ro(path):
    return sqlite3.connect(path.as_uri()+"?mode=ro",uri=True)

def inspect(scenario, archive_sha, revision, head):
    raw=(ROOT/f"{scenario}.zip").read_bytes()
    assert hashlib.sha256(raw).hexdigest() == archive_sha
    with zipfile.ZipFile(io.BytesIO(raw)) as zipped:
        assert zipped.testzip() is None and zipped.namelist() == ["matched.tar.xz"]
        inner=zipped.read("matched.tar.xz")
    prefix=f"matched/run/{scenario}-review/four-file/workspace"
    base=ROOT/f"{scenario}-original"
    with tarfile.open(fileobj=io.BytesIO(inner)) as bundle:
        assert bundle.extractfile("revision").read().decode().strip() == revision
        assert bundle.extractfile("exit-status").read().strip() == b"1"
        members=[m for m in bundle.getmembers() if m.name==prefix or m.name.startswith(prefix+"/")]
        bundle.extractall(base,members=members,filter="data")
    workspace=base/prefix
    for journal in workspace.rglob("*.db-journal"):
        with closing(sqlite3.connect(journal.with_name(journal.name[:-8]))) as db:
            assert db.execute("PRAGMA quick_check").fetchall()==[("ok",)]
    native=native_snapshot(workspace)
    assert len(native[0]) == 4230
    cut=projection_receipt(workspace,require_current=True,verify_current_rows=True)
    assert cut["head"] == cut["acknowledged"] == cut["applied"] == head
    samples=[]
    for i,label in enumerate(("control","candidate","candidate","control")):
        trial=ROOT/f"{scenario}-{i}"
        shutil.copytree(workspace,trial)
        work=trial/"cognitive-workspace.db"
        with closing(ro(work)) as db:
            quota,=db.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta")
            (thread,version),=db.execute("SELECT id,version FROM ci_thread WHERE id=1")
            before=list(db.iterdump())
        split=trial/"cognitive-prepared"
        started=time.monotonic_ns()
        result=subprocess.run([ROOT/label,split/"split-projection.json",trial/"R2",work,
            trial/"cognitive-queue.db",split/"episodic.db",split/"knowledge.db",
            str(thread),str(version),*map(str,quota)],capture_output=True,text=True,timeout=90)
        elapsed=time.monotonic_ns()-started
        assert result.returncode==0,(scenario,label,result.stdout,result.stderr)
        ready,retry,reservations=map(int,result.stdout.split())
        assert (ready,retry,reservations)==(112,16,256 if label=="control" else 128)
        with closing(ro(work)) as db:
            assert list(db.iterdump())==before
        for dbpath in trial.rglob("*.db"):
            with closing(ro(dbpath)) as db:
                assert db.execute("PRAGMA quick_check").fetchall()==[("ok",)]
                assert db.execute("PRAGMA foreign_key_check").fetchall()==[]
        assert projection_receipt(trial,require_current=True,verify_current_rows=True)==cut
        assert native_snapshot(trial)==native
        item={"scope":label,"thread":thread,"version":version,"ready":ready,"retry":retry,
            "reservations":reservations,"elapsed_ns":elapsed}
        samples.append(item)
        print(scenario,json.dumps(item),flush=True)
    return samples

out={name:inspect(name,*cut) for name,cut in CUTS.items()}
(ROOT/"comparison.json").write_text(json.dumps(out,indent=2)+"\n")
