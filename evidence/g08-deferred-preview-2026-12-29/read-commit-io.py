"""Reconcile the source COMMIT profile to the native dispatcher and offer clock."""
from pathlib import Path
import json
import math
import re
import statistics
import sys

trial=Path(sys.argv[1])
clock=json.loads((trial/"scoped-clock.json").read_text())
records=json.loads((trial/"model-transcript.json").read_text())["records"]
offers=[]
for item in records:
    if item["phase"]!="restart_process" or item["stage"]!="concept_reasoning" or item["response"] is None:
        continue
    request=json.loads(item["request"]["messages"][-1]["content"])
    review=request.get("extended_semantic_review")
    if review and review.get("review_pass")==1 and review.get("next_native_event") in range(36,44):
        offers.append((review["next_native_event"],clock["started_ns"]+item["request_elapsed_ns"],item["ordinal"]))
assert [a for a,_,_ in offers]==list(range(36,44))
assert offers[-1][-1]==clock["final_ordinal"]
lines=(trial/"phase-1.log").read_text().splitlines()
assert "[R2-3PO shut down.]" in lines

def rows(prefix):
    return [{key:int(value) for key,value in re.findall(r"(\w+)=(-?\d+)",line)}
            for line in lines if line.startswith(prefix)]

writers=rows("[G08 Writer Stage]")
dispatch=rows("[G08 Native Dispatch]")
commits=rows("[G08 Commit IO] begin=")
assert writers and dispatch and commits
start,stop=offers[0][1], offers[-1][1]
source_dispatch=[d for d in dispatch if d["outer"]==1 and d["recurrent"]==8 and start<=d["begin"]<stop]
assert len(source_dispatch)==241
selected=[w for w in writers if w["bounded"] and w["first"] and
          any(d["begin"]<=w["begin"] and w["end"]<=d["end"] for d in source_dispatch)]
assert len(selected)==len(source_dispatch)
by_group={}
for entry in commits:
    if entry["rc"] or not entry["first"]:
        continue
    key=(entry["first"],entry["last"])
    assert key not in by_group
    by_group[key]=entry
result=[]
for w in selected:
    c=by_group[w["first"],w["last"]]
    assert w["next_cut"]<=c["begin"]<=c["end"]<=w["commit"] and c["errors"]==0
    elapsed=c["end"]-c["begin"]
    total_io=sum(c[name] for name in ("sync","write","delete","truncate"))
    assert 0<=total_io<=elapsed
    result.append({"group_first":w["first"],"group_last":w["last"],"elapsed_ns":elapsed,
                   "measured_io_ns":total_io,"inside_other_ns":elapsed-total_io,
                   "cpu_ns":c["cpu"],"begin":c["begin"],
                   **{name:c[name] for name in ("sync","write","delete","truncate",
                                               "sync_calls","write_calls","delete_calls","truncate_calls")}})
values=sorted(x["elapsed_ns"] for x in result)
keys=("elapsed_ns","measured_io_ns","inside_other_ns","cpu_ns","sync","write","delete","truncate",
      "sync_calls","write_calls","delete_calls","truncate_calls")
totals={key:sum(x[key] for x in result) for key in keys}
report={"selected_commits":len(result),"end_to_end_s":(stop-start)/1e9,
        "median_ns":statistics.median(values),"p99_ns":values[math.ceil(len(values)*.99)-1],
        "max_ns":values[-1],"totals":totals,"commits":result}
(trial/"commit-io-readback.json").write_text(json.dumps(report,indent=2)+"\n")
print(json.dumps({key:value for key,value in report.items() if key!="commits"}))
