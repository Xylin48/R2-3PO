"""Read only retained original-host diagnostic evidence; do not assign gate credit."""
import collections
import hashlib
import json
from pathlib import Path
import sys

ORDER=("control-1","profile-1","profile-2","control-2")
def canonical(o):
    return json.dumps(o,sort_keys=True,separators=(",",":"),ensure_ascii=True).encode()

def trace(path, result):
    scopes={}
    events=collections.defaultdict(list)
    for raw in path.read_text(errors="strict").splitlines():
        if "G08SCOPE\t" in raw:
            f=raw[raw.index("G08SCOPE\t"):].split("\t")
            assert len(f)==17, f
            ident,kind,rc,first,last=map(int,f[1:6])
            assert ident not in scopes
            w0,w1,c0,c1,n,dropped,nested,bad=map(int,f[9:])
            assert not (dropped or nested or bad)
            assert w1>=w0 and c1>=c0
            scopes[ident]={"kind":kind,"rc":rc,"first":first,"last":last,
                           "source":f[6],"target":f[7],"manifest":f[8],
                           "w0":w0,"w1":w1,"c0":c0,"c1":c1,"n":n}
        if "G08EV\t" in raw:
            f=raw[raw.index("G08EV\t"):].split("\t")
            assert len(f)==26, f
            ident,num=map(int,f[1:3])
            v=dict(zip(("line","role","rc"),map(int,f[6:9])))
            v.update(dict(zip(("st0","st1","ch0","ch1","src_ch","dst_ch","cursor",
                "src_state","dst_state","w0","w1","c0","c1","cat_n","cat_w","cat_c"),map(int,f[10:]))))
            v.update(num=num,kind=f[3],phase=f[4],file=f[5],db=f[9])
            events[ident].append(v)
    assert set(scopes)==set(events)
    start=result["observer_started_ns"]+result["request_elapsed_ns"][0]
    end=result["observer_started_ns"]+result["request_elapsed_ns"][-1]
    assert start<end
    summary={}
    details={}
    for label, subset in (
        ("all",list(scopes)),
        ("between_first_last_offer",[i for i,s in scopes.items() if s["w0"]>=start and s["w1"]<=end]),
        ("overlaps_offer_boundary",[i for i,s in scopes.items() if s["w0"]<end and s["w1"]>start and not (s["w0"]>=start and s["w1"]<=end)])):
        aggregate=collections.defaultdict(collections.Counter)
        for i in subset:
            s=scopes[i]
            v=events[i]
            assert [e["num"] for e in v]==list(range(s["n"]))
            assert v[0]["phase"]=="entry" and v[-1]["phase"]=="returned"
            assert all(s["w0"]<=e["w0"]<=e["w1"]<=s["w1"] and s["c0"]<=e["c0"]<=e["c1"]<=s["c1"] for e in v)
            assert s["kind"] in (1,2)
            assert all(e["db"] in (s["source"],s["target"]) for e in v if e["kind"]=="role")
            names={1:"publication",2:"ack"}
            name=names[s["kind"]]
            a=aggregate[(name,"scope",str(s["rc"]))]
            a.update(count=1,wall_ns=s["w1"]-s["w0"],cpu_ns=s["c1"]-s["c0"])
            seen=set()
            for e in v:
                if e["kind"]!="role": continue
                dw=e["w1"]-e["w0"];dc=e["c1"]-e["c0"]
                assert 0<=e["cat_w"]<=dw and 0<=e["cat_c"]<=dc
                assert e["role"] in (0,1)
                # Time nested catalog only once: it is a subset of role time.
                role_name="source" if e["role"]==0 else "target"
                a=aggregate[(name,e["phase"],Path(e["file"]).name+":"+str(e["line"]),role_name,str(e["rc"]))]
                a.update(count=1,role_wall_ns=dw,role_cpu_ns=dc,catalog_wall_ns=e["cat_w"],catalog_cpu_ns=e["cat_c"],catalog_calls=e["cat_n"])
                # These are repeat observations within a PRE-mutation scope,
                # NOT proof that they can be removed or of unchanged schema.
                if e["phase"] in ("both_reserved_prewrite","typed_replay_preflight") and e["rc"]==0:
                    key=(e["db"],e["role"])
                    if key in seen:
                        aggregate[(name,"repeated-pre-mutation-observation",role_name)].update(count=1,role_cpu_ns=dc,role_wall_ns=dw)
                    seen.add(key)
            if i not in details:
                details[i]={"scope":s,"events":v}
        summary[label]=[{"label":list(k),**v} for k,v in sorted(aggregate.items())]
    assert scopes and any(s["kind"]==1 for s in scopes.values()) and any(s["kind"]==2 for s in scopes.values())
    return {"scope_count":len(scopes),"counts_by_interval":{k:len(v) for k,v in (
        ("all",scopes),("contained",[i for i,s in scopes.items() if s["w0"]>=start and s["w1"]<=end]))},
        "request_interval_ns":[start,end],"aggregates":summary}

def main(root):
    runs={}
    for arm in ORDER:
        p=root/arm
        result=json.loads((p/"result.json").read_text())
        records=json.loads((p/"model-transcript.json").read_text())["records"]
        assert result["native_rows"]==4230 and result["initial_counts"]==[52,46] and result["final_counts"]==[52,51]
        assert result["events"]==[65,66,67,68,69]
        assert result["initial_projection"]["current_rows_verified"] is True
        inventories=[]
        for r in records:
            if r["stage"]=="concept_reasoning":
                request=json.loads(r["request"]["messages"][-1]["content"])
                inventories.append({"ordinal":r["ordinal"],"elapsed_ns":r["request_elapsed_ns"],
                    "catalog":request.get("extended_inventory"),"review":request.get("extended_semantic_review")})
        stripped=[{k:v for k,v in r.items() if k!="request_elapsed_ns"} for r in records]
        run={"result":result,"request_reply_sha256":hashlib.sha256(canonical(stripped)).hexdigest(),"inventories":inventories}
        if arm.startswith("profile"):
            run["role_measurements"]=trace(p/"continued.log",result)
        else:
            assert "G08SCOPE\t" not in (p/"continued.log").read_text(errors="replace")
        runs[arm]=run
    first=runs[ORDER[0]]["result"]
    parity={arm:{"initial_cut":r["result"]["initial_projection"]==first["initial_projection"],
        "exact_assessments":r["result"]["assessment_rows_sha256"]==first["assessment_rows_sha256"],
        "semantic_assessments":r["result"]["assessment_semantic_sha256"]==first["assessment_semantic_sha256"],
        "exact_request_reply":r["request_reply_sha256"]==runs[ORDER[0]]["request_reply_sha256"]} for arm,r in runs.items()}
    report={"qualification":False,"scope":"original stopped-cut five-offer diagnostic",
        "control_original":"46eae71a4760a7daeb4e247af809fb5140ec6532","parity":parity,"runs":runs,
        "interpretation_limit":"Separate contained and boundary-overlapping scopes. Catalogue is nested in role CPU/wall. Probe cost and different work must not be treated as a speedup or safe proof omission."}
    (root/"role-profile-readback.json").write_text(json.dumps(report,indent=2,sort_keys=True)+"\n")
    print(json.dumps({"parity":parity,"offer_span_ns":{k:v["result"]["offer_span_ns"] for k,v in runs.items()},
                      "scope_counts":{k:v.get("role_measurements",{}).get("scope_count") for k,v in runs.items()}},sort_keys=True))
    # No comparative materiality claim if any authentic transport/assessment differs.
    assert all(x["initial_cut"] and x["semantic_assessments"] for x in parity.values())
if __name__=="__main__":
    main(Path(sys.argv[1]))
