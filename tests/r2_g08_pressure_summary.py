"""Summarize measured CPU wait and cgroup pressure without reclassifying G08 outcomes."""
import hashlib
import json
from pathlib import Path
import sys

def counters(raw):
    return {key:int(value) for key,value in (line.split() for line in (raw or "").splitlines())}

def matched_thread_intervals(samples):
    # Only consecutive samples of the same process and thread identity
    # contribute. Thread exits and unreadable samples produce no estimate.
    regions = {}
    previous = None
    for sample in samples:
        current = {}
        for core in sample["cores"]:
            scope = core.get("scope")
            if not scope:
                continue
            for task in core.get("threads", ()):
                identity = (core["pid"], core["start_ticks"], task["tid"], task["start_ticks"])
                current[identity] = (scope, task["scheduler_ns"])
        if previous:
            for identity, (scope, end) in current.items():
                if identity not in previous:
                    continue
                old_scope, start = previous[identity]
                if scope != old_scope or any(a>b for a,b in zip(start,end)):
                    continue
                group = regions.setdefault((scope["scenario"],scope["layout"]), [0,0,0,0])
                for i,(a,b) in enumerate(zip(start,end)):
                    group[i] += b-a
                group[3] += 1
        previous = current
    return [{"scenario":scenario,"layout":layout,"scheduler_runtime_ns":v[0],
             "scheduler_wait_ns":v[1],"observed_schedule_count":v[2],"matched_thread_intervals":v[3]}
            for (scenario,layout),v in sorted(regions.items())]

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
    return {"scope":"Partial sampled thread intervals, linked only by exact process working layout and scenario. These times exclude unsampled threads and disappearances.",
            "matched_thread_intervals":matched_thread_intervals(samples),
            "host":host,"trace_sha256":hashlib.sha256(raw).hexdigest(),"samples":len(samples),
            "worker_observed_ns":times[-1]-times[0],"cgroup_cpu_delta":cg,"processes":report}

if __name__ == "__main__":
    print(json.dumps(summarize(Path(sys.argv[1])),indent=2,sort_keys=True))
