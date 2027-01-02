"""Independently join owner scopes, native dispatches and real scheduler waits.
Usage: python3 read_source_phases.py authenticated-producer.zip [expected-sha256]
No source code or native databases are modified; this supplements the
original independent receipt/lineage reader, not a replacement for it.
"""
import bisect
import collections
import hashlib
import json
from pathlib import Path
import statistics
import sys
import zipfile

SOURCE = "r2_ci_prepared_write_source_proof"
PUB = "r2_ci_prepared_project_next_proof"
ACK = "r2_ci_prepared_ack_next_proof"
OWNERS = {SOURCE, PUB, ACK}
SELECT = "r2_ci_prepared_selection_step"

def summary(nodes):
    if not nodes:
        return dict(calls=0)
    walls=sorted(n["wall"] for n in nodes)
    off=sorted(n["wall"]-n["cpu"] for n in nodes)
    return dict(calls=len(nodes),
                wall_ns=sum(walls), cpu_ns=sum(n["cpu"] for n in nodes),
                off_cpu_ns=sum(off),
                exclusive_wall_ns=sum(n["wall"]-n["child_wall"] for n in nodes),
                exclusive_cpu_ns=sum(n["cpu"]-n["child_cpu"] for n in nodes),
                median_wall_ns=statistics.median(walls),
                p90_wall_ns=walls[(len(walls)*90+99)//100-1],
                max_wall_ns=walls[-1], max_off_cpu_ns=off[-1])

def analyze(lines):
    def payload(name):
        return [line.split()[1:] for line in lines if line.startswith(name+" ")]
    def numeric(name):
        return [list(map(int,r)) for r in payload(name)]
    units=numeric("G08_LANE")
    waits=numeric("G08_WAIT")
    slices=numeric("G08_SLICE")
    assert units and waits and len(waits)==len(slices)
    assert all(a[3]<=b[0] for a,b in zip(units,units[1:]))
    assert all(a[1]<=b[0] for a,b in zip(waits,waits[1:]))
    assert all(r[0]<=r[1]<=r[2]<=r[3] and r[4]<=r[5]<=r[6]<=r[7] for r in units)
    assert all(w[2]==s[2] for w,s in zip(waits,slices))
    dispatch_starts=[r[1] for r in units]
    sleep_starts=[r[0] for r in waits]
    forest=[]
    pending=[]
    for row in payload("G08_OWNER"):
        name=row[0]
        depth,semantic,resume,receipt,at,wall,cpu,cw,cc=map(int,row[1:])
        children=[]
        while pending and pending[-1]["depth"]>depth:
            children.append(pending.pop())
        children.reverse()
        assert all(x["depth"]==depth+1 and at<=x["at"]<=x["end"]<=at+wall for x in children)
        assert all(a["end"]<=b["at"] for a,b in zip(children,children[1:]))
        assert sum(x["wall"] for x in children)==cw and sum(x["cpu"] for x in children)==cc
        assert wall>=cw and cpu>=cc
        node=dict(name=name,depth=depth,semantic=semantic,at=at,end=at+wall,wall=wall,cpu=cpu,
                  child_wall=cw,child_cpu=cc,children=children)
        pending.append(node)
        if depth==0:
            assert len(pending)==1
            forest.append(pending.pop())
    assert not pending and forest
    def walk(node):
        yield node
        for child in node["children"]:
            yield from walk(child)
    def loc(node):
        i=bisect.bisect_right(dispatch_starts,node["at"])-1
        assert i>=0 and node["end"]<=units[i][2],node["name"]
        j=bisect.bisect_left(sleep_starts,node["end"])
        assert j<len(waits) and (j==0 or waits[j-1][1]<=node["at"]),node["name"]
        r=units[i]
        return (i,j,f"{r[8]}/{r[9]}/{r[11]}")
    by_lane=collections.defaultdict(lambda:collections.defaultdict(list))
    by_owner=collections.defaultdict(list)
    by_lane_phase=collections.defaultdict(lambda:collections.defaultdict(list))
    owners_by_slice=collections.defaultdict(list)
    tails=[]
    uncontained_phase=[]
    for root in forest:
        for n in walk(root):
            if n["name"] not in OWNERS:
                continue
            i,j,lane=loc(n)
            by_lane[lane][n["name"]].append(n)
            by_owner[n["name"]].append(n)
            owners_by_slice[j].append(n)
            for phase in n["children"]:
                # Direct children only, to avoid double-counting the callback
                # inside staging, or any nested owner scope.
                by_lane_phase[(lane,n["name"])][phase["name"]].append(phase)
            if n["name"]==SOURCE:
                children=collections.defaultdict(list)
                for d in n["children"]:
                    children[d["name"]].append(d)
                assert len(children["source_begin"])==1
                assert len(children["source_commit"])<=1
                if n["wall"]-n["cpu"]>50_000_000:
                    tails.append(dict(lane=lane,slice=j,source_off_cpu_ns=n["wall"]-n["cpu"],
                                      direct_phases={key:summary(value) for key,value in children.items()},
                                      slice_work_ms=slices[j][1],requested_pause_ms=waits[j][2]))
    assert by_owner[SOURCE] and by_owner[PUB] and by_owner[ACK]
    selected=[n for r in forest if r["name"]==SELECT for n in walk(r) if n["name"]==SOURCE]
    assert selected and len(selected)==sum(r["name"]==SELECT for r in forest)
    assert all(len([p for p in n["children"] if p["name"]=="source_commit"])==1 for n in selected)
    selected_phases=collections.defaultdict(list)
    for n in selected:
        for d in n["children"]:
            selected_phases[d["name"]].append(d)
    lane_result={}
    for lane,owners in by_lane.items():
        lane_result[lane]={}
        for name,nodes in owners.items():
            phase=by_lane_phase[(lane,name)]
            lane_result[lane][name]=dict(owner=summary(nodes),direct={k:summary(v) for k,v in phase.items()})
    return dict(owner_scopes={k:summary(v) for k,v in by_owner.items()},
                by_lane=lane_result,selected_source=summary(selected),
                selected_source_direct={k:summary(v) for k,v in selected_phases.items()},
                selected_callback=summary([x for n in selected for x in walk(n) if x["name"]=="source_callback"]),
                source_tail_over_50ms=tails,
                raw_counts=dict(roots=len(forest),units=len(units),slices=len(slices),waits=len(waits)),
                source_slices=len([j for j,nodes in owners_by_slice.items() if any(n["name"]==SOURCE for n in nodes)]))

if __name__=="__main__":
    p=Path(sys.argv[1])
    digest=hashlib.sha256(p.read_bytes()).hexdigest()
    if len(sys.argv)>2:
        assert digest==sys.argv[2]
    with zipfile.ZipFile(p) as z:
        assert z.testzip() is None
        lines=z.read("later-observed/native.log").decode(errors="strict").splitlines()
        result=json.loads(z.read("later-observed/result.json"))
    assert result["exit"]==0
    report=analyze(lines)
    report["archive_sha256"]=digest
    report["binary_sha256"]=result["binary_sha256"]
    report["endpoint"]=result["endpoint"]
    print(json.dumps(report,indent=2,sort_keys=True))
