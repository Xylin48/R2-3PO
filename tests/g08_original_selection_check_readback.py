"""Original stopped-cut detached selection trace reader and DB reconciliation."""
import collections,hashlib,json,sqlite3,sys
from pathlib import Path

def encode(v):
    if isinstance(v,bytes):return {"blob":v.hex()}
    return v

def db_read(root):
    result={}
    for path in sorted(root.rglob("*.db")):
        with sqlite3.connect(path.resolve().as_uri()+"?mode=ro",uri=True) as db:
            assert db.execute("pragma integrity_check").fetchall()==[("ok",)],path
            assert db.execute("pragma foreign_key_check").fetchall()==[],path
            tables={}
            for name,sql in db.execute("select name,sql from sqlite_schema where type='table' order by name"):
                quoted='"'+name.replace('"','""')+'"'
                rows=[json.dumps([encode(x) for x in row],separators=(",",":"),ensure_ascii=True) for row in db.execute("select * from "+quoted)]
                h=hashlib.sha256()
                for row in sorted(rows):h.update(row.encode()+b"\n")
                tables[name]={"schema":sql,"count":len(rows),"sha256":h.hexdigest()}
            result[str(path.relative_to(root))]=tables
    assert len(result)==9,list(result)
    return result

def trace(path,count):
    lines=path.read_text().splitlines()
    h=lines[0].split("\t")
    assert h[0]=="G08WHOLE1" and len(h)==7
    n,roots,overflow,invalid,clock,top=map(int,h[1:])
    assert n==len(lines)-1 and roots==count and not(overflow or invalid or clock or top)
    events={}
    children=collections.defaultdict(list)
    for line in lines[1:]:
        f=line.split("\t")
        assert len(f)==11
        i,p=map(int,f[:2])
        assert i==len(events)+1 and 0<=p<i
        detail,rc,a,b,w0,w1,c0,c1=map(int,f[3:])
        assert 0<w0<=w1 and 0<c0<=c1
        if p:
            par=events[p]
            assert par["w0"]<=w0<=w1<=par["w1"] and par["c0"]<=c0<=c1<=par["c1"]
        else:assert f[2]=="slice"
        events[i]={"tag":f[2],"rc":rc,"detail":detail,"w0":w0,"w1":w1,"c0":c0,"c1":c1}
        children[p].append(i)
    for ids in children.values():
        for a,b in zip(ids,ids[1:]):
            assert events[a]["w1"]<=events[b]["w0"] and events[a]["c1"]<=events[b]["c0"]
    total=collections.defaultdict(collections.Counter)
    for i,e in events.items():
        dw=e["w1"]-e["w0"];dc=e["c1"]-e["c0"]
        ew=dw-sum(events[j]["w1"]-events[j]["w0"] for j in children[i])
        ec=dc-sum(events[j]["c1"]-events[j]["c0"] for j in children[i])
        assert ew>=0 and ec>=0
        total[e["tag"]].update(n=1,cpu_ns=dc,wall_ns=dw,exclusive_cpu_ns=ec,exclusive_wall_ns=ew)
    assert sum(x["exclusive_cpu_ns"] for x in total.values())==total["slice"]["cpu_ns"]
    assert sum(x["exclusive_wall_ns"] for x in total.values())==total["slice"]["wall_ns"]
    assert total["selection_check"]["n"]==count and total["selection_callback"]["n"]==count
    return {"events":n,"roots":roots,"scopes":dict(total)}

def main(root):
    result={}
    allowed={"ci_extended_progress_cache_v1","ci_extended_progress_rebuild_v1","ci_extended_gap_cursor_v1",
             "ci_extended_root_cursor_v1","ci_extended_rank_cursor_v1"}
    for cut in ("initial","later"):
        arms={}
        for arm in ("control-1","profile-1","profile-2","control-2"):
            p=root/cut/arm
            r=json.loads((p/"result.json").read_text())
            a=json.loads((p/"before.json").read_text())
            b=json.loads((p/"after.json").read_text())
            assert a.keys()==b.keys()
            changes=[]
            for db in a:
                assert a[db].keys()==b[db].keys()
                for name in a[db]:
                    if a[db][name]!=b[db][name]:
                        changes.append([db,name])
                        assert db=="cognitive-workspace.db" and name in allowed,(cut,arm,db,name)
            item={"result":r,"selection_construction_cache_changes":changes}
            if arm.startswith("profile"):
                item["trace"]=trace(p/"selection-trace.tsv",r["count"])
            else:assert not (p/"selection-trace.tsv").exists()
            arms[arm]=item
        first=arms["control-1"]["result"]
        assert all({k:v for k,v in a["result"].items() if k not in ("cpu_ns","wall_ns")}==
                   {k:v for k,v in first.items() if k not in ("cpu_ns","wall_ns")} for a in arms.values())
        result[cut]=arms
    (root/"selection-readback.json").write_text(json.dumps(result,indent=2,sort_keys=True)+"\n")
    print(json.dumps(result,sort_keys=True))

if __name__=="__main__":
    if sys.argv[1]=="db":Path(sys.argv[3]).write_text(json.dumps(db_read(Path(sys.argv[2])),sort_keys=True)+"\n")
    else:main(Path(sys.argv[1]))
