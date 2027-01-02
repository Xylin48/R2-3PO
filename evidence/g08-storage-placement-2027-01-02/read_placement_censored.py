"""Independent readback of the completed and right-censored original placement arms.
Preserve the initial reader failure and incomplete endpoint. This does not
reclassify the disk-b bound as a three-receipt success or rerun the producer.
"""
from collections import Counter
import math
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
            count=len(audit["verified_new_assessments"])
            assert count==(2 if name=="disk-b" else 3)
            assert audit["verified_new_assessments"]==EXPECTED[:count]
            assert audit["actual_model_stages"]=={"concept_reasoning":count}
            assert audit["native"]["counts"]==[(2,52),(56,46+count)]
            assert audit["native"]["checkpoint"]==[(1,101+count)]
            samples=[json.loads(line) for line in (arm/"samples.jsonl").read_text().splitlines()]
            assert all(a["at_ns"]<b["at_ns"] and a["second_pass"]<=b["second_pass"]
                       for a,b in zip(samples,samples[1:]))
            visible=[next((s["at_ns"] for s in samples if s["second_pass"]>=n),None) for n in (47,48,49)]
            assert all(v is not None and v<=120_000_000_000 for v in visible[:count])
            assert all(v is None for v in visible[count:])
            assert samples[-1]["second_pass"]==46+count
            if count==3:
                assert audit["endpoint"]=="three-new-second-pass-assessments" and audit["three_new_visible_ns"]==visible[2]
            else:
                assert audit["endpoint"]=="120-second-window" and audit["three_new_visible_ns"] is None
                assert samples[-1]["at_ns"]>=119_000_000_000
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
            versions=[r["version"] for r in audit["clocks"]["per_selection"] if r["complete"] and 101<=r["version"]<101+count]
            assert versions==list(range(101,101+count))
            refresh=[totals(arm.joinpath("native.log").read_text(),version) for version in versions]
            model=json.loads((arm/"model-transcript.json").read_text())["records"]
            sync=[v for k,v in vfs["by_role_operation"].items() if k.endswith("/sync")]
            result=json.loads((arm/"result.json").read_text())
            end=result["started_ns"]+visible[1]
            trace=(arm/"dispatch-vfs.tsv").read_text().splitlines()
            events=[tuple(map(int,line.split("\t"))) for line in trace[1:]]
            assert all(e[-1] in (0,522) or (e[6]==8 and e[-1]==5) for e in events)
            def sync_distribution(es):
                es=[e for e in es if e[6]==5]
                wall=sorted(e[1]-e[0] for e in es)
                assert wall
                cpu=sum(e[3]-e[2] for e in es)
                return dict(calls=len(wall),wall_ns=sum(wall),cpu_ns=cpu,off_cpu_ns=sum(wall)-cpu,
                            median_ns=statistics.median(wall),p99_ns=wall[math.ceil(.99*len(wall))-1],
                            max_ns=wall[-1],over_10ms=sum(x>10_000_000 for x in wall),over_50ms=sum(x>50_000_000 for x in wall))
            lanes=[tuple(map(int,line.split()[1:])) for line in log if line.startswith("G08_LANE ")]
            waits=[tuple(map(int,line[line.index("G08_WAIT "):].split()[1:])) for line in log if "G08_WAIT " in line]
            prefix=[l for l in lanes if l[2]<=end]
            dw=sum(l[2]-l[1] for l in prefix)
            dc=sum(l[6]-l[5] for l in prefix)
            prefix_summary=dict(visible_ns=visible[1],sync=sync_distribution([e for e in events if e[1]<=end]),
                                dispatch=dict(calls=len(prefix),wall_ns=dw,cpu_ns=dc,off_cpu_ns=dw-dc),
                                actual_sleep_ns=sum(max(0,min(end,b)-a) for a,b,_ in waits if a<end))
            sync_roles={str(role):sync_distribution([e for e in events if e[4]==role])
                        for role in (1,2,3,4)}
            def aggregate(vs):
                return {k:sum(v[k] for v in vs) for k in ("calls","wall_ns","cpu_ns","off_cpu_ns")}
            records[name]=dict(medium=medium,placement=placement,native=audit,refresh=refresh,
                               endpoint_complete=count==3,censored=count!=3,visible_ns=visible,
                               last_sample_ns=samples[-1]["at_ns"],common_prefix=prefix_summary,
                               sync_distribution=sync_distribution(events),sync_distribution_by_role=sync_roles,
                               lock_busy_count=sum(e[-1]==5 for e in events),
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
                "two_receipt_visible_ns":[r["common_prefix"]["visible_ns"] for r in a],
                "prefix_sync_calls":[r["common_prefix"]["sync"]["calls"] for r in a],
                "prefix_sync_off_cpu_ns":[r["common_prefix"]["sync"]["off_cpu_ns"] for r in a],
                "prefix_dispatch_wall_ns":[r["common_prefix"]["dispatch"]["wall_ns"] for r in a],
                "prefix_dispatch_cpu_ns":[r["common_prefix"]["dispatch"]["cpu_ns"] for r in a],
                "prefix_sleep_ns":[r["common_prefix"]["actual_sleep_ns"] for r in a]}.items()}
        # Effective request equivalence is a reported observation, not
        # presumed merely because oracle choices and receipt rows match.
        equivalence=dict(common_two_effective_requests=len({tuple(r["effective_requests"][:2]) for r in records.values()})==1,
                         common_two_responses=len({tuple(r["responses"][:2]) for r in records.values()})==1,
                         complete_final_projection=len({payload_hash(r["native"]["native"]["projection"]) for r in records.values() if r["endpoint_complete"]})==1)
        assert all(equivalence.values())
    else:
        group={}
        equivalence={}
    save(out/"placement-censored-readback.json",dict(worker=worker,arms=records,verification_failures=failures,common_prefix_means=group,equivalence=equivalence,full_endpoint_success=not failures and all(r["endpoint_complete"] for r in records.values())))
    print(json.dumps(dict(means=group,equivalence=equivalence,failures=list(failures)),sort_keys=True),flush=True)
    return bool(failures)

if __name__=="__main__":
    root,raw=(Path(x).resolve() for x in sys.argv[1:])
    raise SystemExit(main(root,raw))
