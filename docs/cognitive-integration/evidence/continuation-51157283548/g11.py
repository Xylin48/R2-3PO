import hashlib,json,collections
from pathlib import Path
base=Path("cross/run/run")
data=(base/"workload-progress.json").read_bytes()
assert hashlib.sha256(data).hexdigest()=="1ecef64595bf2295b49c4a5c437d479580942b083ac24cc793a6eb60949635fd"
x=json.loads(data)
assert x["status"]=="failed" and x["revisions"]["baseline"]=="d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc"
miss=[];ctrl={}
for r in x["results"]:
 files=[p for p in (base/str(r["trial"])/r["source"]).glob("*/model-transcript.json") if hashlib.sha256(p.read_bytes()).hexdigest()==r["model_observation"]["sha256"]]
 assert len(files)==1
 records=json.loads(files[0].read_bytes())["records"]
 for i,q in enumerate(r["foreground_requests"]):
  s=q["scenario"]
  ctrl.setdefault((r["source"],i),set()).add(q["control_sha256"])
  if s["passed"]:continue
  assert r["source"]=="baseline"
  z,=[z for z in records if z["stage"]=="foreground_answer" and z["request"]["messages"]==s["actual_messages"]]
  assert z["response"] and z["request"]["options"]["num_predict"]==1024
  src,=s["native_sources"]
  assert src["event"]==29 and all(src[k] not in m["content"] for m in s["actual_messages"] for k in ("user","reply"))
  miss.append([str(files[0]),i,z["phase"]])
assert len(miss)==16 and len(set(m[0] for m in miss))==12
print(len(x["results"]),collections.Counter(z[2] for z in miss),[i for i in range(35) if ctrl["baseline",i]!=ctrl["candidate",i]])
print(collections.Counter(z.split(":")[0] for z in x["acceptance_errors"]))
