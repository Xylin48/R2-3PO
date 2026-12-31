"""Independently validate original-host nested trace and actual readbacks.

Exclusive CPU/wall accounting subtracts direct children exactly once.
No gate credit, no extrapolation from legacy double-countable probes.
Only fully contained host roots count in the between-offers partition;
boundary overlap is reported separately, never prorated into CPU.
"""
import collections
import hashlib
import json
from pathlib import Path
import sys

ORDER=("control-1","profile-1","profile-2","control-2")
def canonical(obj):
    return json.dumps(obj,sort_keys=True,separators=(",",":"),ensure_ascii=True).encode()

def trace(path,result):
    rows=path.read_text().splitlines()
    h=rows[0].split("\t")
    assert h[0]=="G08WHOLE1" and len(h)==7
    n,nroots,overflow,invalid,clock_error,top=map(int,h[1:])
    assert n==len(rows)-1 and n and nroots and not (overflow or invalid or clock_error or top)
    events={}
    children=collections.defaultdict(list)
    roots=[]
    for row in rows[1:]:
        f=row.split("\t")
        assert len(f)==11
        i,p=map(int,f[:2])
        assert i==len(events)+1 and 0<=p<i
        d,rc,a,b,w0,w1,c0,c1=map(int,f[3:])
        assert 0<w0<=w1 and 0<c0<=c1
        e={"id":i,"parent":p,"tag":f[2],"detail":d,"rc":rc,"extra":a,"extra2":b,
           "w0":w0,"w1":w1,"c0":c0,"c1":c1,"wall_ns":w1-w0,"cpu_ns":c1-c0}
        if p:
            par=events[p]
            assert par["w0"]<=w0<=w1<=par["w1"]
            assert par["c0"]<=c0<=c1<=par["c1"]
            e["root"]=par["root"]
            e["ancestors"]=par["ancestors"]+[p]
            children[p].append(i)
        else:
            assert e["tag"]=="slice"
            e["root"]=i
            e["ancestors"]=[]
            roots.append(i)
        events[i]=e
    assert len(roots)==nroots
    for ids in [roots,*children.values()]:
        for a,b in zip(ids,ids[1:]):
            assert events[a]["w1"]<=events[b]["w0"],(a,b,"wall overlap")
            assert events[a]["c1"]<=events[b]["c0"],(a,b,"CPU overlap")
    for i,e in events.items():
        for unit in ("cpu_ns","wall_ns"):
            value=e[unit]-sum(events[j][unit] for j in children[i])
            assert value>=0,(i,unit,value)
            e["exclusive_"+unit]=value
    start=result["observer_started_ns"]+result["request_elapsed_ns"][0]
    end=result["observer_started_ns"]+result["request_elapsed_ns"][-1]
    assert start<end
    inside={i for i in roots if events[i]["w0"]>=start and events[i]["w1"]<=end}
    overlapping={i for i in roots if events[i]["w0"]<end and events[i]["w1"]>start and i not in inside}
    assert inside
    # Exact model request receive clocks must lie within recorded real
    # reasoning model call windows (clock shared across child/parent).
    calls=[e for e in events.values() if e["tag"]=="reason_model"]
    stamps=[result["observer_started_ns"]+t for t in result["request_elapsed_ns"]]
    assert len(calls)==len(stamps)==5
    assert all(e["w0"]<=t<=e["w1"] and e["rc"]==1 for e,t in zip(calls,stamps))
    def context(e):
        a=[events[i] for i in e["ancestors"]]+[e]
        tags=[x["tag"] for x in a]
        if "publication" in tags: return "publication"
        if "ack" in tags: return "ack"
        if any(x["tag"]=="projection_probe" and x["rc"]==0 for x in a): return "idle_projection"
        for tag in ("native_sweep","concept_native_step","concept_payload_observe","selection_step","reason_payload",
                    "reason_accept","source_history","source_recent","source_feed","queue_maintenance",
                    "semantic_maintenance","extended_lane","knowledge_lane","concept_discovery","reason_input",
                    "optional_reasoning","optional_formation"):
            if tag in tags:return tag
        return "other"
    out={}
    for label,group in (("all",set(roots)),("contained",inside),("boundary",overlapping)):
        counts=collections.defaultdict(collections.Counter)
        ctx=collections.defaultdict(collections.Counter)
        lane=collections.defaultdict(collections.Counter)
        exclusive=collections.Counter()
        for e in events.values():
            if e["root"] not in group: continue
            tag=e["tag"]
            metrics={k:e[k] for k in ("cpu_ns","wall_ns","exclusive_cpu_ns","exclusive_wall_ns")}
            metrics["n"]=1
            counts[(tag,e["detail"],e["rc"])].update(metrics)
            ctx[(context(e),tag)].update(metrics)
            exclusive.update({tag:e["exclusive_cpu_ns"]})
            if tag=="dispatch":
                lane[(e["extra"],e["extra2"],e["rc"])].update(metrics)
        rtot={unit:sum(events[i][unit] for i in group) for unit in ("cpu_ns","wall_ns")}
        assert sum(exclusive.values())==rtot["cpu_ns"]
        assert sum(v["exclusive_wall_ns"] for v in counts.values())==rtot["wall_ns"]
        out[label]={"roots":len(group),**rtot,
            "tag_status":[{"tag":t,"detail":d,"rc":rc,**v} for (t,d,rc),v in sorted(counts.items())],
            "context_tag":[{"context":c,"tag":t,**v} for (c,t),v in sorted(ctx.items())],
            "dispatch":[{"outer_lane":o,"recurrent_lane":r,"rc":rc,**v} for (o,r,rc),v in sorted(lane.items())],
            "exclusive_cpu_ns":dict(exclusive),
            "requested_pause_ms":sum(events[i]["rc"] for i in group)}
    root_overlap=sum(max(0,min(events[i]["w1"],end)-max(events[i]["w0"],start)) for i in roots)
    assert root_overlap<=end-start
    return {"event_count":n,"root_count":nroots,"request_interval_ns":[start,end],
            "root_overlap_wall_ns":root_overlap,"outside_root_wall_ns":end-start-root_overlap,
            "partitions":out}

def main(root):
    arms={}
    for arm in ORDER:
        p=root/arm
        r=json.loads((p/"result.json").read_text())
        records=json.loads((p/"model-transcript.json").read_text())["records"]
        assert r["native_rows"]==4230 and r["initial_counts"]==[52,46] and r["final_counts"]==[52,51]
        assert r["events"]==[65,66,67,68,69] and r["initial_projection"]["current_rows_verified"] is True
        assert r["initial_projection"]["head"]==9646
        clean=[{k:v for k,v in x.items() if k!="request_elapsed_ns"} for x in records]
        req=[]
        for x in records:
            if x["stage"]=="concept_reasoning":
                payload=json.loads(x["request"]["messages"][-1]["content"])
                req.append({"ordinal":x["ordinal"],"elapsed_ns":x["request_elapsed_ns"],
                            "inventory":payload.get("extended_inventory"),
                            "review":payload.get("extended_semantic_review")})
        row={"result":r,"effective_request_reply_sha256":hashlib.sha256(canonical(clean)).hexdigest(),
             "inventory_at_request":req,"scheduler_summary":[line for line in (p/"continued.log").read_text(errors="replace").splitlines()
                         if "[R2 Prepared Scheduler]" in line or "[R2 Scheduler Probes]" in line]}
        if arm.startswith("profile"):
            row["trace"]=trace(p/"whole-host.tsv",r)
        else:
            assert not (p/"whole-host.tsv").exists()
        arms[arm]=row
    first=arms[ORDER[0]]
    parity={}
    for k,v in arms.items():
        parity[k]={"initial_cut":v["result"]["initial_projection"]==first["result"]["initial_projection"],
                   "assessment_rows":v["result"]["assessment_rows_sha256"]==first["result"]["assessment_rows_sha256"],
                   "semantic":v["result"]["assessment_semantic_sha256"]==first["result"]["assessment_semantic_sha256"],
                   "effective_transport":v["effective_request_reply_sha256"]==first["effective_request_reply_sha256"],
                   "final_cut":v["result"]["final_projection"]==first["result"]["final_projection"]}
    report={"qualification":False,"original":"46eae71a4760a7daeb4e247af809fb5140ec6532",
            "parity":parity,"arms":arms,
            "limits":"CPU and wall inclusive metrics overlap; exclusive subtracts direct children. Outside-root wall includes scheduler sleep AND other work. Final cut and work may differ. Root trace is periodic prepared host only; no claimed whole-process CPU or measured safe proof omission."}
    (root/"whole-host-readback.json").write_text(json.dumps(report,indent=2,sort_keys=True)+"\n")
    print(json.dumps({"parity":parity,"offer_span_ns":{k:v["result"]["offer_span_ns"] for k,v in arms.items()},
        "profile_event_count":{k:v.get("trace",{}).get("event_count") for k,v in arms.items()}},sort_keys=True))
    assert all(x["initial_cut"] and x["semantic"] for x in parity.values())

if __name__=="__main__":
    main(Path(sys.argv[1]))
