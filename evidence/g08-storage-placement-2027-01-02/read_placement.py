"""Independent same-binary placement readback, including per-arm native receipts."""
from collections import Counter
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3
import statistics
import sys
import traceback

here=Path(__file__).resolve().parent
prior=here.parent/"g08-later-second-pass-2027-01-02"
sys.path.insert(0,str(prior))
sys.path.insert(0,str(here.parent/"g08-dispatch-vfs-2027-01-02"))
from auth_second import authenticate
from read_second import verify_arm
from measure_ordinary_lanes import totals
from read_dispatch_vfs import analyze
from run_second import save

ORDER=(("disk-a","disk"),("memory-a","memory"),("memory-b","memory"),("disk-b","disk"))
EXPECTED=[(101,47,65,1,1),(102,48,66,1,1),(103,49,67,1,1)]

def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def payload_hash(x):return hashlib.sha256(json.dumps(x,sort_keys=True,separators=(",",":"),ensure_ascii=False).encode()).hexdigest()
def main(root,raw):
    out=root/"evidence"
    original,info=authenticate(raw,root/"independent-input")
    worker=json.loads((out/"worker.json").read_text())
    completed=json.loads((out/"completed.json").read_text())
    assert completed["binary_sha256"]==worker["binary_sha256"]
    assert worker["order"]==[list(x) for x in ORDER]
    records={}
    failures={}
    for name,medium in ORDER:
        arm=out/name
        try:
            case=json.loads((arm/"case.json").read_text())
            assert case==dict(name=name,medium=medium,status="completed"),case
            placement=json.loads((arm/"placement.json").read_text())
            assert placement["medium"]==medium
            assert (placement["mount"]["fstype"]=="tmpfs")== (medium=="memory")
            assert sha(arm/"r2-offline-conversation")==worker["binary_sha256"]==placement["binary_sha256"]
            # Reopen all original stores; validate exact archived receipt
            # prefix, oracle replies, new native receipts and canonical suffix.
            audit=verify_arm(arm,original,info)
            assert audit["binary_sha256"]==worker["binary_sha256"]
            assert audit["verified_new_assessments"]==EXPECTED
            assert audit["actual_model_stages"]=={"concept_reasoning":3}
            assert audit["three_new_visible_ns"] is not None
            assert audit["three_new_visible_ns"]<=120_000_000_000
            assert audit["native"]["counts"]==[(2,52),(56,49)]
            assert audit["native"]["checkpoint"]==[(1,104)]
            native=audit["native"]["projection"]
            assert native["acknowledged"]==native["applied"]==native["head"] and native["current_rows_verified"]
            dbs={}
            for db in sorted((arm/"workspace").rglob("*.db")):
                relative=str(db.relative_to(arm/"workspace"))
                with closing(sqlite3.connect(db.as_uri()+"?mode=ro",uri=True)) as con:
                    assert con.execute("PRAGMA integrity_check").fetchall()==[("ok",)]
                    assert con.execute("PRAGMA foreign_key_check").fetchall()==[]
                    (journal,),=con.execute("PRAGMA journal_mode").fetchall()
                    assert journal==("wal" if relative.startswith("R2/") else "delete")
                dbs[relative]=journal
            assert len(dbs)==9
            log=(arm/"native.log").read_text().splitlines()
            assert not any(marker in x for x in log for marker in ("ERROR: AddressSanitizer","LeakSanitizer","runtime error:"))
            vfs=analyze(log,(arm/"dispatch-vfs.tsv").read_text().splitlines())
            versions=[r["version"] for r in audit["clocks"]["per_selection"] if r["complete"] and r["version"] in (101,102,103)]
            assert versions==[101,102,103]
            refresh=[totals(arm.joinpath("native.log").read_text(),version) for version in versions]
            model=json.loads((arm/"model-transcript.json").read_text())["records"]
            sync=[v for k,v in vfs["by_role_operation"].items() if k.endswith("/sync")]
            def aggregate(vs):
                return {k:sum(v[k] for v in vs) for k in ("calls","wall_ns","cpu_ns","off_cpu_ns")}
            records[name]=dict(medium=medium,placement=placement,native=audit,refresh=refresh,
                               sync=aggregate(sync),all_vfs=aggregate(vfs["by_role"].values()),
                               dispatch=aggregate(vfs["dispatches"].values()),vfs=vfs,
                               effective_requests=[payload_hash(x["request"]) for x in model],
                               responses=[payload_hash(x["response"]) for x in model],
                               journal_modes=dbs)
        except Exception:
            failures[name]=traceback.format_exc()
            print(failures[name],file=sys.stderr,flush=True)
    if len(records)==4:
        assert len({r["placement"]["dev"] for r in records.values() if r["medium"]=="disk"})==1
        assert not ({r["placement"]["dev"] for r in records.values() if r["medium"]=="disk"} &
                    {r["placement"]["dev"] for r in records.values() if r["medium"]=="memory"})
        group={}
        for medium in ("disk","memory"):
            a=[r for r in records.values() if r["medium"]==medium]
            group[medium]={k:statistics.mean(values) for k,values in {
                "receipt_visible_ns":[r["native"]["three_new_visible_ns"] for r in a],
                "sync_calls":[r["sync"]["calls"] for r in a],
                "sync_off_cpu_ns":[r["sync"]["off_cpu_ns"] for r in a],
                "dispatch_wall_ns":[r["dispatch"]["wall_ns"] for r in a],
                "dispatch_cpu_ns":[r["dispatch"]["cpu_ns"] for r in a],
                "sleep_ns":[r["native"]["clocks"]["actual_sleep_ns"] for r in a]}.items()}
        # Effective request equivalence is a reported observation, not
        # presumed merely because oracle choices and receipt rows match.
        equivalence=dict(effective_requests=len({tuple(r["effective_requests"]) for r in records.values()})==1,
                         responses=len({tuple(r["responses"]) for r in records.values()})==1,
                         final_projection=len({payload_hash(r["native"]["native"]["projection"]) for r in records.values()})==1)
    else:
        group={}
        equivalence={}
    save(out/"placement-readback.json",dict(worker=worker,arms=records,failures=failures,means=group,equivalence=equivalence))
    print(json.dumps(dict(means=group,equivalence=equivalence,failures=list(failures)),sort_keys=True),flush=True)
    return bool(failures)

if __name__=="__main__":
    root,raw=(Path(x).resolve() for x in sys.argv[1:])
    raise SystemExit(main(root,raw))
