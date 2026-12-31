"""Attribute observed inventory costs to each original owner and subcall."""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import sys

PARENTS = ("concept_review", "native_inventory_observed", "root_next")

def inspect(trace, count):
    raw = trace.read_bytes()
    header, *rows = raw.decode("ascii").splitlines()
    kind, n, roots, overflow, invalid, clock, top = header.split("\t")
    assert kind=="G08WHOLE1" and int(n)==len(rows) and int(roots)==count
    assert (overflow,invalid,clock,top)==("0","0","0","0")
    events = [None]
    children = defaultdict(list)
    owners = {}
    for row in rows:
        i, p, label, detail, rc, _, _, w0, w1, c0, c1 = row.split("\t")
        i,p,detail,rc,w0,w1,c0,c1 = map(int,(i,p,detail,rc,w0,w1,c0,c1))
        assert i==len(events) and 0<=p<i
        if label=="inventory_observed":
            owner=events[p][1]
            assert owner in PARENTS and rc==1
            owners[i]=(owner,i)
        elif p in owners:
            owners[i]=owners[p]
        events.append((p,label,detail,rc,w0,w1,c0,c1))
        children[p].append(i)
    found = defaultdict(Counter)
    for i, (owner, _) in owners.items():
        p,label,detail,rc,w0,w1,c0,c1=events[i]
        w = w1-w0
        c = c1-c0
        ew = w-sum(events[j][5]-events[j][4] for j in children[i])
        ec = c-sum(events[j][7]-events[j][6] for j in children[i])
        assert ew>=0 and ec>=0
        found[owner,label].update(n=1,cpu_ns=c,wall_ns=w,exclusive_cpu_ns=ec,exclusive_wall_ns=ew)
    result={}
    for owner in PARENTS:
        scopes={label:m for (parent,label),m in found.items() if parent==owner}
        for label in ("inventory_observed","inventory_boundary","inventory_pass_row","inventory_present",
                      "history_epoch","pending_epoch","candidate_window","cue_coverage"):
            assert scopes[label]["n"]>=count, (owner,label,scopes)
        assert scopes["inventory_observed"]["n"]==count
        for clock in ("cpu_ns","wall_ns"):
            assert scopes["inventory_observed"][clock]==sum(m["exclusive_"+clock] for m in scopes.values())
        result[owner]=scopes
    native=[e for e in events[1:] if e[1]=="native_inventory_observed"]
    assert len(native)==count and all(e[3]==0 for e in native)
    assert sum(len(ids) for ids in children.values())==len(rows)
    return {"events":len(rows),"sha256":hashlib.sha256(raw).hexdigest(),"scopes":result,
            "native_incomplete_returns":len(native)}

def main(root):
    reference=json.loads((root/"selection-readback.json").read_text())
    out={}
    for cut in ("initial","later"):
        out[cut]={}
        source=(root/cut/"control-1/before.json").read_bytes()
        for name, data in reference[cut].items():
            p=root/cut/name
            assert (p/"before.json").read_bytes()==(p/"after.json").read_bytes()==source
            assert not (p/"stderr.log").stat().st_size
            if name.startswith("profile"):
                m=inspect(p/"selection-trace.tsv",data["result"]["count"])
                assert sum(s["inventory_observed"]["cpu_ns"] for s in m["scopes"].values())==data["trace"]["scopes"]["inventory_observed"]["cpu_ns"]
                out[cut][name]=m
    serialized=json.dumps(out,sort_keys=True)
    (root/"inventory-readback.json").write_text(serialized+"\n")
    print(serialized)

if __name__=="__main__":
    main(Path(sys.argv[1]))
