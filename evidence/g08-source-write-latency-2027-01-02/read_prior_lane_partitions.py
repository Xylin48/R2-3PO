"""Replay the archived early/later lane correlation and older whole-host partitions.
Pass three original raw ZIPs in the order early, later, whole-host.
No live execution or database mutation. Original archive hashes are pinned.
"""
import bisect
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import sys
import zipfile

PINS=("33e5bc9150e6d722ed091cddefaa20aed37decdbaf718c68d494dd748dc0229c",
      "6c7e380994dac93dc6b13511db5610ddab076479a5d4581ca51180f3db914145",
      "f17656f5187eb6ad4bde3f59c45a6e9abea92091d4587818594e590a26e44992")
OWNER=("r2_ci_prepared_write_source_proof","r2_ci_prepared_project_next_proof","r2_ci_prepared_ack_next_proof")

def check(path,pin):
    assert hashlib.sha256(path.read_bytes()).hexdigest()==pin
    z=zipfile.ZipFile(path)
    assert z.testzip() is None
    return z

def ordinary(z):
    lines=z.read("later-observed/native.log").decode().splitlines()
    def rows(name):
        return [tuple(map(int,line.split()[1:])) for line in lines if line.startswith(name+" ")]
    waits,lanes,slices=rows("G08_WAIT"),rows("G08_LANE"),rows("G08_SLICE")
    all_waits=[tuple(map(int,line[line.index("G08_WAIT "):].split()[1:])) for line in lines if "G08_WAIT " in line]
    assert len(slices)==len(waits) and len(all_waits)==len(waits)+1
    assert all(a[3]<=b[0] for a,b in zip(lanes,lanes[1:]))
    assert all(a[1]<=b[0] for a,b in zip(all_waits,all_waits[1:]))
    assert all(w[2]==s[2] for w,s in zip(waits,slices))
    lane_at=[r[1] for r in lanes]
    sleep_at=[r[0] for r in waits]
    selected=set()
    groups=defaultdict(list)
    for line in lines:
        if not line.startswith("G08_OWNER "):continue
        _,name,*fields=line.split()
        if name not in OWNER:continue
        d,sem,resume,receipt,at,wall,cpu,cw,cc=map(int,fields)
        i=bisect.bisect_right(lane_at,at)-1
        assert i>=0 and at+wall<=lanes[i][2]
        j=bisect.bisect_left(sleep_at,at+wall)
        assert j<len(waits) and (not j or waits[j-1][1]<=at)
        groups[name].append((wall,cpu))
        if name==OWNER[0]:selected.add(j)
    assert len(selected)==len(groups[OWNER[0]])
    def summary(js):
        return dict(slices=len(js),work_ms=sum(slices[j][1] for j in js),
                    requested_ms=sum(waits[j][2] for j in js),
                    actual_ns=sum(waits[j][1]-waits[j][0] for j in js),
                    capped=sum(waits[j][2]==1000 for j in js))
    lg=defaultdict(lambda:[0,0,0])
    for l in lanes:
        g=lg[f"{l[8]}/{l[9]}/{l[11]}"];g[0]+=1;g[1]+=l[2]-l[1];g[2]+=l[6]-l[5]
    return dict(selected=summary(sorted(selected)),other=summary([j for j in range(len(waits)) if j not in selected]),
                owner={k:dict(calls=len(v),wall_ns=sum(x[0] for x in v),cpu_ns=sum(x[1] for x in v)) for k,v in groups.items()},
                returned_lanes=dict(lg),full_sleep=dict(n=len(all_waits),requested_ms=sum(r[2] for r in all_waits),actual_ns=sum(r[1]-r[0] for r in all_waits)))

def whole(z,arm):
    lines=z.read(f"{arm}/whole-host.tsv").decode().splitlines()
    magic,n,root_count,*errors=lines[0].split("\t")
    assert magic=="G08WHOLE1" and not any(map(int,errors))
    events={}
    children=defaultdict(list)
    for line in lines[1:]:
        i,p,tag,detail,rc,extra,extra2,w0,w1,c0,c1=line.split("\t")
        i,p,detail,rc,extra,extra2,w0,w1,c0,c1=map(int,(i,p,detail,rc,extra,extra2,w0,w1,c0,c1))
        assert i==len(events)+1 and 0<=p<i and w0<=w1 and c0<=c1
        e=(i,p,tag,extra,extra2,w0,w1,c0,c1)
        events[i]=e
        children[p].append(e)
    assert len(events)==int(n) and len(children[0])==int(root_count)
    for p,rows in children.items():
        assert all(a[6]<=b[5] and a[8]<=b[7] for a,b in zip(rows,rows[1:]))
        if p:
            e=events[p]
            assert all(e[5]<=x[5]<=x[6]<=e[6] and e[7]<=x[7]<=x[8]<=e[8] for x in rows)
    def off(e):
        return (e[6]-e[5])-(e[8]-e[7])
    def tx_union(e):
        if e[2] in ("source_write","knowledge_write","publication","ack"):return off(e)
        return sum(tx_union(x) for x in children[e[0]])
    by=defaultdict(lambda:[0,0,0,0])
    for e in events.values():
        if e[2]!="dispatch":continue
        a=by[f"{e[3]}/{e[4]}"];a[0]+=1;a[1]+=e[6]-e[5];a[2]+=e[8]-e[7];a[3]+=tx_union(e)
    return dict(records=len(events),lanes={k:dict(calls=v[0],wall_ns=v[1],cpu_ns=v[2],off_cpu_ns=v[1]-v[2],
                 tx_off_cpu_ns=v[3],residual_off_cpu_ns=v[1]-v[2]-v[3]) for k,v in by.items()})

if __name__=="__main__":
    assert len(sys.argv)==4
    paths=[Path(s) for s in sys.argv[1:]]
    with check(paths[0],PINS[0]) as e,check(paths[1],PINS[1]) as l,check(paths[2],PINS[2]) as w:
        report=dict(early=ordinary(e),later=ordinary(l),whole={a:whole(w,a) for a in ("profile-1","profile-2")})
    print(json.dumps(report,sort_keys=True,indent=2))
