"""Run the same authenticated cut and original controls across ABBA arms."""
from pathlib import Path
import json
import subprocess
import sys

root, original, cue, legacy, donor, driver, reducer = (Path(p).resolve() for p in sys.argv[1:])
summaries=[]
for ordinal, (name, source) in enumerate((("original",original),("cue",cue),("cue",cue),("original",original)),1):
    arm=root/"evidence"/f"{ordinal}-{name}"
    (arm/"evidence").mkdir(parents=True)
    with (arm/"driver.log").open("w") as log:
        native=subprocess.run([sys.executable,"-B",driver,arm,legacy,source,donor],stdout=log,stderr=subprocess.STDOUT)
    with (arm/"reducer.log").open("w") as log:
        reduced=subprocess.run([sys.executable,"-B",reducer,arm/"evidence"],stdout=log,stderr=subprocess.STDOUT) if native.returncode==0 else None
    run=arm/"evidence/native/result.json"
    numbers=arm/"evidence/refresh-readback.json"
    value={"arm":ordinal,"kind":name,"native_status":native.returncode,
           "reduction_status":None if reduced is None else reduced.returncode}
    if run.is_file():
        data=json.loads(run.read_text())
        value.update({k:data[k] for k in ("after","before","admitted","requests","end_reason",
            "slice_ms","requested_pause_ms","binary_sha256","host_metric_lines")})
    if numbers.is_file():
        trace=json.loads(numbers.read_text())
        value.update({k:trace[k] for k in ("refresh_units","advances","ordinary","earned","outcomes",
                      "first_ready_ns","scopes")})
        if trace["first_ready_ns"] is not None and trace["gate"]:
            value["gate_to_ready_ns"]=trace["first_ready_ns"]-trace["gate"][0][0]
    summaries.append(value)
    print(json.dumps(value,sort_keys=True),flush=True)
(root/"evidence"/"matched-readiness.json").write_text(json.dumps(summaries,indent=2,sort_keys=True)+"\n")
assert all(arm["native_status"]==arm["reduction_status"]==0 for arm in summaries)
assert all(a["before"]==summaries[0]["before"] for a in summaries)
