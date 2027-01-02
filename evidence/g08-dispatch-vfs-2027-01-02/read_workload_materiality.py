"""Read-only materiality analysis from exact prior archived evidence.

The sleep arithmetic is a fixed-trajectory sensitivity calculation,
not a predicted runtime or permission to alter the scheduler.
"""
import bisect
from collections import Counter,defaultdict
import hashlib
import io
import json
import math
from pathlib import Path
import statistics
import sys
import tarfile
import zipfile

PINS={
"18099864416":"3833a968673282eba3589cc588b3c5218c6e454684583ad9e331aa46533b133a",
"18296246872":"f17656f5187eb6ad4bde3f59c45a6e9abea92091d4587818594e590a26e44992",
"18452117802":"33e5bc9150e6d722ed091cddefaa20aed37decdbaf718c68d494dd748dc0229c",
"18455559978":"6c7e380994dac93dc6b13511db5610ddab076479a5d4581ca51180f3db914145",
"18457816103":"d91caab262cba3b1202a26e6eb96cd8ca9b7d2dcceaefcfed0c203014e73d05a",
"18457582691":"06b5858ef18bee58a717916e3cd60d03977674ecba0c3d192fe5585ffaa73866"}
def archive(root,key):
    p=root/(key+".zip")
    assert hashlib.sha256(p.read_bytes()).hexdigest()==PINS[key]
    z=zipfile.ZipFile(p)
    assert z.testzip() is None
    return z

def chronology(root):
    with archive(root,"18099864416") as z:
        raw=z.read("matched.tar.xz")
    assert hashlib.sha256(raw).hexdigest()=="aff79ac893c83559d35c6ca3efddd457f2900194991f9f2122d087e44d58cd6c"
    with tarfile.open(fileobj=io.BytesIO(raw),mode="r:xz") as t:
        assert t.extractfile("revision").read().decode().strip()=="46eae71a4760a7daeb4e247af809fb5140ec6532"
        rec=json.load(t.extractfile("matched/run/deferred-review/four-file/model-transcript.json"))["records"]
    groups=defaultdict(list)
    for x in rec:
        if x["stage"]!="concept_reasoning":continue
        e=json.loads(x["request"]["messages"][-1]["content"])["extended_semantic_review"]
        groups[(x["phase"],e["review_pass"])].append((x,e))
    assert {k:len(v) for k,v in groups.items()}=={("initial_process",1):17,("restart_process",1):37,("restart_process",2):46}
    summary={}
    for k,rows in groups.items():
        v=[x["request_elapsed_ns"] for x,e in rows]
        intervals=[b-a for a,b in zip(v,v[1:])]
        summary["/".join(map(str,k))]=dict(n=len(v),first_ns=v[0],last_ns=v[-1],span_ns=v[-1]-v[0],
                    median_interval_ns=statistics.median(intervals),first_event=rows[0][1].get("next_native_event"),
                    last_event=rows[-1][1].get("next_native_event"))
    fg=[x for x in rec if x["phase"]=="restart_process" and x["stage"]=="foreground_answer"]
    second=groups[("restart_process",2)]
    assert len(fg)==32 and second[-1][1]["visited_roots"]==45
    return dict(phases=summary,foreground_first_ns=fg[0]["request_elapsed_ns"],foreground_last_ns=fg[-1]["request_elapsed_ns"],
                last_second_pass_minus_last_foreground_ns=second[-1][0]["request_elapsed_ns"]-fg[-1]["request_elapsed_ns"],
                second_pass_between_stages=Counter(x["stage"] for x in rec
                  if second[0][0]["ordinal"]<x["ordinal"]<second[-1][0]["ordinal"]))

def slices(root,key):
    with archive(root,key) as z:
        log=z.read("later-observed/native.log").decode().splitlines()
        trace=z.read("later-observed/dispatch-vfs.tsv").decode().splitlines() if "later-observed/dispatch-vfs.tsv" in z.namelist() else None
    def rows(k):return [tuple(map(int,l.split()[1:])) for l in log if l.startswith(k+" ")]
    s,w=rows("G08_SLICE"),rows("G08_WAIT")
    assert len(s)==len(w) and all(a[2]==b[2] for a,b in zip(s,w))
    assert all(a[2]==max(80,4*a[1]) for a in s if a[2]<1000)
    result=dict(slices=len(s),work_ms=sum(x[1] for x in s),requested_ms=sum(x[2] for x in s),
                floor=sum(x[2]==80 for x in s),cap=sum(x[2]==1000 for x in s),
                cap_slow=sum(x[2]==1000 and x[1]>=250 for x in s),
                cap_other=sum(x[2]==1000 and x[1]<250 for x in s))
    if trace:
        magic,n,overflow=trace[0].split("\t")
        assert magic=="G08VFS1" and int(n)==len(trace)-1 and overflow=="0"
        ws=[x[0] for x in w];sync=Counter()
        for l in trace[1:]:
            a,b,c,d,role,flags,op,detail,rc=map(int,l.split("\t"))
            if op!=5:continue
            j=bisect.bisect_left(ws,b)
            assert j<len(w) and (j==0 or w[j-1][1]<=a)
            sync[j]+=b-a-(d-c)
        lower=upper=floor=0
        for j,delta in sync.items():
            old=s[j][1];pa=s[j][2];d=delta/1e6
            assert d>=0
            if pa<1000:
                lower+=pa-max(80,4*max(0,old-math.floor(d)))
                upper+=pa-max(80,4*max(0,old-math.ceil(d)))
                floor+=pa==80
            elif old>=250:
                # The optimistic upper envelope assumes the original
                # backlog/advance/interrupt flags permit a fast pause.
                upper+=pa-min(1000,max(80,4*max(0,old-math.ceil(d))))
        result["fixed_slice_arithmetic"]=dict(sync_slices=len(sync),off_cpu_ns=sum(sync.values()),
                    pause_reduction_lower_ms=lower,pause_reduction_upper_ms=upper,
                    optimistic_work_plus_pause_reduction_ms=sum(sync.values())/1e6+upper,
                    floor_limited_sync_slices=floor)
    return result

def whole(root):
    result={}
    with archive(root,"18296246872") as z:
        for arm in ("profile-1","profile-2"):
            ls=z.read(arm+"/whole-host.tsv").decode().splitlines()
            magic,n,roots,*errors=ls[0].split("\t")
            assert magic=="G08WHOLE1" and not any(map(int,errors))
            nodes={};ch=defaultdict(list);lanes=defaultdict(Counter)
            for line in ls[1:]:
                i,p,t,detail,rc,x,y,w0,w1,c0,c1=line.split("\t")
                i,p,detail,rc,x,y,w0,w1,c0,c1=map(int,(i,p,detail,rc,x,y,w0,w1,c0,c1))
                assert i==len(nodes)+1 and 0<=p<i and w0<=w1 and c0<=c1
                nodes[i]=(p,t,x,y,w0,w1,c0,c1);ch[p].append(i)
            assert len(nodes)==int(n) and len(ch[0])==int(roots)
            for p,children in ch.items():
                if p:
                    a=nodes[p]
                    assert all(a[4]<=nodes[i][4]<=nodes[i][5]<=a[5] and a[6]<=nodes[i][6]<=nodes[i][7]<=a[7] for i in children)
                assert all(nodes[a][5]<=nodes[b][4] and nodes[a][7]<=nodes[b][6] for a,b in zip(children,children[1:]))
            def walk(i,lane=None):
                p,t,x,y,w0,w1,c0,c1=nodes[i]
                ex=c1-c0-sum(nodes[j][7]-nodes[j][6] for j in ch[i])
                assert ex>=0
                if t=="dispatch":
                    assert lane is None
                    lane=f"{x}/{y}"
                if lane is not None:lanes[lane][t]+=ex
                for j in ch[i]:walk(j,lane)
            for i in ch[0]:walk(i)
            all_cpu=Counter();other=Counter()
            for lane,c in lanes.items():
                all_cpu.update(c)
                if lane!="1/8":other.update(c)
            result[arm]=dict(records=len(nodes),exclusive_cpu_ns=all_cpu,nonselection_exclusive_cpu_ns=other,
                             by_lane=lanes,total_dispatch_cpu_ns=sum(all_cpu.values()),
                             nonselection_cpu_ns=sum(other.values()),
                             nonselection_role_catalog_fraction=(other["role"]+other["catalog"])/sum(other.values()))
    return result

if __name__=="__main__":
    root=Path(sys.argv[1])
    print(json.dumps(dict(chronology=chronology(root),slices={k:slices(root,k) for k in list(PINS)[2:]},whole=whole(root)),sort_keys=True,indent=2))
