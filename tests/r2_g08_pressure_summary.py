"""Summarize measured CPU wait and cgroup pressure without reclassifying G08 outcomes."""
import hashlib
import json
from pathlib import Path
import sys

def counters(raw):
    return {key:int(value) for key,value in (line.split() for line in (raw or "").splitlines())}

def summarize(path):
    raw = path.read_bytes()
    rows = [json.loads(line) for line in raw.splitlines()]
    host, *samples = rows
    assert host["kind"] == "host" and all(s["kind"]=="sample" for s in samples)
    assert len(samples)>=2
    times = [s["monotonic_ns"] for s in samples]
    assert all(a<b for a,b in zip(times,times[1:]))
    probes = {}
    for row in samples:
        for core in row["cores"]:
            identity = core["pid"],core["start_ticks"]
            probes.setdefault(identity, []).append((row["monotonic_ns"],core))
    report = []
    for identity, values in sorted(probes.items(),key=lambda x:x[1][0][0]):
        start,first = values[0]
        end,last = values[-1]
        delta = None
        if len(values)>1 and first["scheduler_ns"] and last["scheduler_ns"]:
            a,b = first["scheduler_ns"],last["scheduler_ns"]
            assert len(a)==len(b)==3 and all(x<=y for x,y in zip(a,b))
            delta = [y-x for x,y in zip(a,b)]
        report.append({"pid":identity[0],"start_ticks":identity[1],"samples":len(values),
            "first_observed_ns":start,"last_observed_ns":end,"observed_ns":end-start,
            "scheduler_runtime_ns":delta[0] if delta else None,
            "scheduler_wait_ns":delta[1] if delta else None,
            "observed_schedule_count":delta[2] if delta else None})
    first, last = counters(samples[0]["cpu_stat"]),counters(samples[-1]["cpu_stat"])
    cg = {key:last[key]-first[key] for key in first.keys()&last.keys() if last[key]>=first[key]}
    return {"scope":"portable only over sampled windows; no per-layout attribution without native process joins",
            "host":host,"trace_sha256":hashlib.sha256(raw).hexdigest(),"samples":len(samples),
            "worker_observed_ns":times[-1]-times[0],"cgroup_cpu_delta":cg,"processes":report}

if __name__ == "__main__":
    print(json.dumps(summarize(Path(sys.argv[1])),indent=2,sort_keys=True))
