#!/usr/bin/env python3
"""Detached original owner timing on archived, authenticated stopped cuts."""
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tarfile
import zipfile
from contextlib import closing
from collections import defaultdict

def sha(b):
    return hashlib.sha256(b).hexdigest()

def inspect(folder, layout):
    paths = [folder / "cognitive-single/roles.db"] if layout == "one" else [
        folder / f"cognitive-{name}.db" for name in ("workspace","queue","index")]
    result = {}
    for p in paths:
        with closing(sqlite3.connect(p)) as db:
            assert db.execute("PRAGMA quick_check").fetchall() == [("ok",)]
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
            db.execute("PRAGMA query_only=ON")
            db.execute("BEGIN")
            schema = db.execute("SELECT type,name,tbl_name,sql FROM sqlite_schema ORDER BY type,name").fetchall()
            tables = {}
            def canonical(row):
                return json.dumps([{"blob": x.hex()} if isinstance(x,bytes) else x for x in row],
                                  ensure_ascii=True, allow_nan=False, separators=(",",":"))
            for typ, name, _, _ in schema:
                if typ != "table":
                    continue
                quoted = '"' + name.replace('"','""') + '"'
                rows = sorted(canonical(row) for row in db.execute("SELECT * FROM " + quoted))
                tables[name] = {"count":len(rows),"sha256":sha("\n".join(rows).encode())}
            result[p.relative_to(folder).as_posix()] = {
                "schema":sha(json.dumps(schema,ensure_ascii=True).encode()),"tables":tables}
    return result

def extract(archive, folder, scenario, layout):
    prefix = f"matched/run/{scenario}-review/{layout}-file/workspace/"
    names = set(archive.getnames())
    bases = ["cognitive-single/roles.db","cognitive-single/expectation.bin"] if layout == "one" else [
        f"cognitive-{name}.db" for name in ("workspace","queue","index")]
    for base in bases:
        assert prefix+base in names, (prefix,base)
        for ext in ("","-wal","-shm","-journal"):
            name = prefix+base+ext
            if name not in names:
                continue
            member = archive.getmember(name)
            assert member.isfile()
            dst = folder/(base+ext)
            dst.parent.mkdir(parents=True,exist_ok=True)
            with archive.extractfile(member) as source, dst.open("xb") as target:
                shutil.copyfileobj(source,target)
    return bases

def read_trace(path):
    stages = defaultdict(lambda: {"calls":0,"elapsed_ns":0})
    grouped = defaultdict(list)
    semantics = []
    for line in path.read_text().splitlines():
        p = line.split("\t")
        if p[0] == "step":
            _, visit, stage, rc, advanced, elapsed = p
            stages[stage]["calls"] += 1
            stages[stage]["elapsed_ns"] += int(elapsed)
            semantics.append(p[:-1])
        elif p[0] == "state":
            semantics.append(p)
        elif p[0] == "sql":
            _, group, calls, vm, ns, query = p
            grouped[group].append({"calls":int(calls),"vm":int(vm),"profile_ns":int(ns),
                                   "sql":bytes.fromhex(query).decode("utf8")})
        else:
            raise AssertionError(line)
    return dict(stages), dict(grouped), semantics

def main():
    scenario, layout, artifact, expected_sha, control, candidate, archive_path, driver, output = sys.argv[1:]
    archive_path, driver, output = map(Path,(archive_path,driver,output))
    output.mkdir(parents=True,exist_ok=True)
    blob = archive_path.read_bytes()
    assert sha(blob) == expected_sha
    with zipfile.ZipFile(io.BytesIO(blob)) as z:
        assert z.testzip() is None and z.namelist() == ["matched.tar.xz"]
        inner = z.read("matched.tar.xz")
    with tarfile.open(fileobj=io.BytesIO(inner)) as archive:
        assert archive.extractfile("revision").read().decode().strip() == control
        assert int(archive.extractfile("exit-status").read()) == 1
        seed = output/"seed"
        bases = extract(archive,seed,scenario,layout)
    before=inspect(seed,layout)
    with closing(sqlite3.connect(seed/bases[0])) as db:
        thread, version = db.execute("SELECT thread,max(version) FROM ci_concept_checkpoint GROUP BY thread").fetchall()[0]
        assert thread == 1 and version > 0
        assert db.execute("SELECT count(*) FROM ci_extended_decision_v1").fetchone()==(0,)
    binaries = {}
    for label, ref in (("control",control),("candidate",candidate)):
        source = output/f"source-{label}"
        subprocess.run(["git","worktree","add","--detach",str(source),ref],check=True)
        assert subprocess.check_output(["git","-C",str(source),"rev-parse","HEAD"],text=True).strip()==ref
        binary = output/f"driver-{label}"
        cmd = ["cc","-std=c11","-Wall","-Wextra","-Werror","-O2","-I"+str(source),"-I"+str(source/"tests"),
               str(driver),"-lsqlite3","-lcrypto","-ljson-c","-lpthread","-lm","-o",str(binary)]
        (output/f"{label}-compile.json").write_text(json.dumps(cmd))
        subprocess.run(cmd,check=True)
        binaries[label] = binary
    result = {"scenario":scenario,"layout":layout,"original_artifact":int(artifact),"outer":expected_sha,"inner":sha(inner),
              "sources":{"control":control,"candidate":candidate},"thread":thread,"version":version,
              "binary_sha256":{k:sha(v.read_bytes()) for k,v in binaries.items()},"before":before,"arms":[]}
    ref_semantics=ref_after=None
    for i,(label,mode) in enumerate([("control","elapsed"),("candidate","elapsed"),("candidate","elapsed"),
                                     ("control","elapsed"),("control","profile"),("candidate","profile")]):
        folder=output/f"arm-{i}-{label}-{mode}"
        shutil.copytree(seed,folder)
        args=[str(binaries[label]),layout,mode,str(folder/bases[0]),str(folder/bases[1]),
              str(folder/bases[2]) if layout=="three" else "-",str(thread),str(version)]
        log=output/f"arm-{i}.tsv"
        with log.open("w") as out,(output/f"arm-{i}.stderr").open("w") as err:
            status=subprocess.run(args,stdout=out,stderr=err,timeout=600).returncode
        assert status==0,(i,label,mode,status)
        stages,queries,semantics=read_trace(log)
        after=inspect(folder,layout)
        if ref_semantics is None:
            ref_semantics=semantics
            ref_after=after
        assert semantics==ref_semantics,(i,"unit sequence differs")
        assert after==ref_after,(i,"native logical rows differ")
        result["arms"].append({"label":label,"mode":mode,"stages":stages,"queries":queries,
                               "semantic_sha256":sha(json.dumps(semantics).encode()),"after":after})
        (output/"report.json").write_text(json.dumps(result,indent=2,sort_keys=True))
        shutil.rmtree(folder)
    print(json.dumps({"scenario":scenario,"layout":layout,"thread":thread,"version":version,
          "arms":[{"label":a["label"],"mode":a["mode"],"stages":a["stages"],
                   "queries":{k:{"calls":sum(x["calls"] for x in v),"vm":sum(x["vm"] for x in v),
                                 "top":sorted(v,key=lambda x:x["vm"],reverse=True)[:5]} for k,v in a["queries"].items()}}
                  for a in result["arms"]]},sort_keys=True))

if __name__=="__main__":
    main()
