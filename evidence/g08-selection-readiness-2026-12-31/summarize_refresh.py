"""Independently account for refresh units, actual ready gates and nested work."""
from collections import Counter, defaultdict
import json
from pathlib import Path
import sys

def payloads(lines, label):
    prefix = label + " "
    return [line[line.index(prefix):].split()[1:] for line in lines if prefix in line]

def read_events(path):
    lines = path.read_text(errors="replace").splitlines()
    scopes = defaultdict(Counter)
    parents = []
    events = defaultdict(list)
    for fields in payloads(lines, "G08_OWNER"):
        name = fields[0]
        depth, _, _, _, at, wall, cpu, child_w, child_c = map(int,fields[1:])
        nested = []
        while parents and parents[-1][0] > depth:
            nested.append(parents.pop())
        assert all(row[0] == depth+1 and row[1]>=at and row[1]+row[2]<=at+wall for row in nested)
        assert sum(row[2] for row in nested) == child_w and sum(row[3] for row in nested) == child_c
        assert wall>=child_w and cpu>=child_c
        parents.append((depth,at,wall,cpu))
        scopes[name].update(calls=1,elapsed_ns=wall,thread_cpu_ns=cpu,
                            exclusive_elapsed_ns=wall-child_w,exclusive_thread_cpu_ns=cpu-child_c)
        if not depth:
            assert len(parents)==1
            events[name].append((at,wall,cpu))
            parents.clear()
    assert not parents
    refresh=[list(map(int,row)) for row in payloads(lines,"G08_REFRESH")]
    gate=[list(map(int,row)) for row in payloads(lines,"G08_GATE_CURSOR")]
    root="r2_ci_prepared_selection_step"
    assert len(refresh)==len(events[root])
    for row,node in zip(refresh,events[root],strict=True):
        begin,thread,version,before,after,count,extra,outcome,result=row
        assert 0<=before<=after<=count and after-before<=1 and thread>0 and version>0
        assert begin<=node[0]
        assert extra in (0,1)
    ready=[row for row in gate if row[1]>0 and row[2]==1]
    assert all(row[3]==row[4] for row in ready)
    gate_history=Counter((row[1]>0,row[2],row[3],row[4]) for row in gate)
    slices=[list(map(int,row)) for row in payloads(lines,"G08_SLICE")]
    pauses=Counter(row[2] for row in slices)
    return {
        "scopes":scopes,"refresh":refresh,"gate":gate,"slice_count":len(slices),
        "requested_pause_ms":sum(row[2] for row in slices),
        "pause_histogram":pauses,"slice_work_ms":sum(row[1] for row in slices),
        "gate_counts":[[*k,v] for k,v in sorted(gate_history.items())],
        "refresh_units":len(refresh),
        "advances":sum(row[4]-row[3] for row in refresh),
        "ordinary":sum(row[6]==0 for row in refresh),
        "earned":sum(row[6]==1 for row in refresh),
        "outcomes":Counter(row[7] for row in refresh),
        "first_ready_ns":ready[0][0] if ready else None,
    }

if __name__=="__main__":
    root=Path(sys.argv[1])
    report=read_events(root/"native/native.log")
    (root/"refresh-readback.json").write_text(json.dumps(report,indent=2,sort_keys=True)+"\n")
    print(json.dumps({k:v for k,v in report.items() if k not in ("gate","refresh")},indent=2,sort_keys=True))
