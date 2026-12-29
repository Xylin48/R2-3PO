#!/usr/bin/env python3
"""Compare exact read-side validation on authenticated latest stopped stores."""
from contextlib import closing
import hashlib, io, json, os, shutil, sqlite3, statistics, subprocess, sys, tarfile, zipfile
from pathlib import Path

def sha(b):
    return hashlib.sha256(b).hexdigest()

def inspect(folder):
    out={}
    for p in folder.rglob("*.db"):
        with closing(sqlite3.connect(p)) as db:
            assert db.execute("PRAGMA quick_check").fetchall()==[("ok",)]
            assert db.execute("PRAGMA foreign_key_check").fetchall()==[]
            db.execute("PRAGMA query_only=ON")
            db.execute("BEGIN")
            schema=db.execute("SELECT type,name,tbl_name,sql FROM sqlite_schema ORDER BY type,name").fetchall()
            result={}
            for kind,name,_,_ in schema:
                if kind!="table":
                    continue
                def row_key(row):
                    return json.dumps([{"blob":x.hex()} if isinstance(x,bytes) else x for x in row],
                                      ensure_ascii=True,allow_nan=False,separators=(",",":"))
                rows=sorted(row_key(row) for row in db.execute('SELECT * FROM "'+name.replace('"','""')+'"'))
                result[name]=[len(rows),sha("\n".join(rows).encode())]
            out[p.relative_to(folder).as_posix()]={"schema":sha(json.dumps(schema).encode()),"tables":result}
    assert out
    return out

def main():
    layout,control,candidate,original,driver,out=sys.argv[1:]
    original,driver,out=map(Path,(original,driver,out))
    out.mkdir(parents=True,exist_ok=True)
    raw=original.read_bytes()
    assert sha(raw)=="3833a968673282eba3589cc588b3c5218c6e454684583ad9e331aa46533b133a"
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        assert z.testzip() is None and z.namelist()==["matched.tar.xz"]
        inner=z.read("matched.tar.xz")
    assert sha(inner)=="aff79ac893c83559d35c6ca3efddd457f2900194991f9f2122d087e44d58cd6c"
    prefix=f"matched/run/deferred-review/{layout}/workspace/"
    bases={"one-file":["cognitive-single/roles.db","cognitive-single/expectation.bin"],
           "three-file":["cognitive-index.db"],
           "four-file":["cognitive-prepared/knowledge.db","cognitive-prepared/episodic.db",
                        "cognitive-prepared/split-projection.json"]}[layout]
    seed=out/"seed"
    with tarfile.open(fileobj=io.BytesIO(inner)) as t:
        assert t.extractfile("revision").read().decode().strip()==control
        assert t.extractfile("exit-status").read().strip()==b"1"
        names=set(t.getnames())
        for base in bases:
            assert prefix+base in names
            for suffix in ("","-journal","-wal","-shm"):
                name=prefix+base+suffix
                if name in names:
                    m=t.getmember(name)
                    assert m.isfile()
                    p=seed/(base+suffix)
                    p.parent.mkdir(parents=True,exist_ok=True)
                    p.write_bytes(t.extractfile(m).read())
    before=inspect(seed)
    with closing(sqlite3.connect(seed/bases[0])) as db:
        ((cid,),)=db.execute("SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
        assert cid>0
    bins={}
    for label,rev in (("control",control),("candidate",candidate)):
        source=out/f"source-{label}"
        subprocess.run(["git","worktree","add","--detach",str(source),rev],check=True)
        assert subprocess.check_output(["git","-C",str(source),"rev-parse","HEAD"],text=True).strip()==rev
        assert subprocess.check_output(["git","-C",str(source),"hash-object","r2_ci_prepared_scheduler.h"],text=True).strip()=="73d276b52fa0f67b95545457ebc65bd829182c1d"
        target=out/f"probe-{label}"
        cmd=["cc","-std=c11","-O1","-Wall","-Wextra","-Werror","-g","-fsanitize=address,undefined","-fno-sanitize-recover=all","-fno-omit-frame-pointer","-no-pie",
             "-I"+str(source),"-I"+str(source/"tests"),str(driver),"-lsqlite3","-lcrypto","-ljson-c","-lpthread","-lm","-o",str(target)]
        (out/f"{label}-compile.json").write_text(json.dumps(cmd))
        subprocess.run(cmd,check=True)
        bins[label]=target
    result={"layout":layout,"candidate":cid,"original_outer":sha(raw),"original_inner":sha(inner),
            "revisions":{"control":control,"candidate":candidate},"binaries":{k:sha(v.read_bytes()) for k,v in bins.items()},
            "before":before,"arms":[]}
    canonical=None
    for i,(label,mode) in enumerate([("control",0),("candidate",0),("candidate",0),("control",0),("control",1),("candidate",1)]):
        folder=out/f"copy-{i}"
        shutil.copytree(seed,folder)
        args=[str(bins[label]),layout,str(folder/bases[0]),
              str(folder/bases[1]) if len(bases)>1 else "-",
              str(folder/bases[2]) if len(bases)>2 else "-",str(cid),"40",str(mode)]
        log=out/f"arm-{i}.tsv"
        with log.open("w") as f,(out/f"arm-{i}.stderr").open("w") as e:
            rc=subprocess.run(args,stdout=f,stderr=e,timeout=180).returncode
        assert rc==0,(i,rc)
        lines=log.read_text().splitlines()
        semantic=[l for l in lines if not l.startswith("metric\t")]
        if canonical is None: canonical=semantic
        assert semantic==canonical,(label,mode)
        assert inspect(folder)==before,(label,mode,"logical data changed")
        metrics={}
        for l in lines:
            if l.startswith("metric\t"):
                _,group,it,ns,calls,vm,sqlns=l.split("\t")
                metrics[("review","finish")[int(group)]]={"iterations":int(it),"ns":int(ns),"sql_calls":int(calls),"vm_steps":int(vm),"sql_ns":int(sqlns)}
        assert set(metrics)=={"review","finish"}
        result["arms"].append({"label":label,"profile":mode,"metrics":metrics,
            "semantic_sha256":sha("\n".join(semantic).encode())})
        (out/"report.json").write_text(json.dumps(result,indent=2,sort_keys=True))
        shutil.rmtree(folder)
    summary={"layout":layout,"candidate":cid,"semantic_sha256":result["arms"][0]["semantic_sha256"],"arms":result["arms"]}
    print(json.dumps(summary,sort_keys=True))

if __name__=="__main__":
    main()
