"""Read the exact stopped original ordinary deferred cut and test owner replay."""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

from authentic_boundary import boundary, db_ro, digest, encode, inspect, inventory
from r2_cognitive_compatibility import native_snapshot

def protected(work):
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        result=[]
        for table, keys in (
            ("ci_concept_checkpoint","thread,version"), ("ci_concept_reasoning","id"),
            ("ci_concept_reasoning_source","receipt,slot"), ("ci_extended_deferred_v1","thread,version"),
            ("ci_extended_retry_v1","thread,version"), ("ci_extended_assessment","thread,start_version,ordinal"),
            ("ci_extended_synthesis","thread,start_version,through_count"),
        ):
            result.append((table,db.execute(f"SELECT * FROM {table} ORDER BY {keys}").fetchall()))
    return hashlib.sha256(encode(result).encode()).hexdigest()

def run(name, binary, root, work, before, pin, content, native):
    trial=root/"evidence"/name
    trial.mkdir()
    copy=trial/"workspace"
    shutil.copytree(work,copy)
    assert inventory(copy)==pin
    split=copy/"cognitive-prepared"
    (thread,version),=before["checkpoint"]
    args=[binary,split/"split-projection.json",copy/"R2",copy/"cognitive-workspace.db",
          copy/"cognitive-queue.db",split/"episodic.db",split/"knowledge.db",
          "sequence",*map(str,(thread,version,*before["quota"]))]
    with (trial/"owner-units.txt").open("w") as out,(trial/"owner-scopes.txt").open("w") as err:
        try:
            finished=subprocess.run(args,stdout=out,stderr=err,timeout=45)
            status=finished.returncode
        except subprocess.TimeoutExpired:
            status=124
    after=boundary(copy)
    assert inventory(work)==pin and native_snapshot(copy)==native
    assert after["projection"]==before["projection"]
    assert protected(copy)==content and not after["decisions"]
    units=[line.split(":") for line in (trial/"owner-units.txt").read_text().splitlines() if line]
    sequence=[int(row[1]) for row in units]
    if status==0:
        assert sequence[-3:]==[3,3,3] and 3 not in sequence[:-3]
        assert sequence==sorted(sequence)
        (manifest,position,seal),=after["stage"]
        assert position==80 and after["verify"]==[(80,1)]
        assert all((mid,offered)==(manifest.lower(),seal.lower()) for _,_,_,_,mid,offered in units[-3:])
    record=dict(arm=name,exit=status,binary_sha256=digest(binary),before=before,after=after,
                protected_sha256=content,units=sequence,thread_cpu_ns=sum(int(row[3]) for row in units),
                elapsed_ns=sum(int(row[2]) for row in units))
    (trial/"result.json").write_text(encode(record)+"\n")
    print(encode(record),flush=True)
    return record

if __name__=="__main__":
    root,archive,historical,current,profile=(Path(p).resolve() for p in sys.argv[1:])
    work,state=inspect(root/"original",archive,"deferred","e65943843b926eb33d4e1f57059bcea180e643ab0a7d1c1c8c08301a9d254253")
    assert state["native_revision"]=="29adb60577d41436d2277ab42bf0be74f4c830d6"
    assert state["inner_sha256"]=="eb6159bd9f7e380855a9f7f45b648ba544f2d64f040dcd2faf5862dc764421e0"
    assert state["counts"]==[(2,52),(56,53)] and state["synthesis"]==[(56,27,53)]
    assert state["checkpoint"]==[(1,135)] and not state["decisions"]
    assert state["projection"]["head"]==17252 and state["projection"]["current_rows_verified"]
    native=native_snapshot(work)
    assert len(native[0])==4230
    pin=inventory(work)
    content=protected(work)
    (root/"evidence"/"authenticated-input.json").write_text(encode(dict(boundary=state, files=pin,protected=content))+"\n")
    results=[]
    for name,binary in (("historical",historical),("current-1",current),("profiled-1",profile),
                        ("profiled-2",profile),("current-2",current)):
        results.append(run(name,binary,root,work,state,pin,content,native))
    (root/"evidence"/"historical-deferred-results.json").write_text(encode(results)+"\n")
