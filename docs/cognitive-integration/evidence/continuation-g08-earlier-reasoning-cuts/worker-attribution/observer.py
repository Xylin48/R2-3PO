"""Sample scheduler pressure around a disposable original qualification run."""
import json
import os
from pathlib import Path
import signal
import sys
import time

stopping = False
def stop(signum, frame):
    global stopping
    stopping = True

signal.signal(signal.SIGTERM, stop)
signal.signal(signal.SIGINT, stop)
PROC = Path("/proc")
CGROUP = Path("/sys/fs/cgroup")

def read(path):
    try:
        return path.read_text().strip()
    except (OSError, UnicodeError):
        return None

def pressure(root, resource):
    raw = read(root / f"{resource}.pressure")
    if raw is None and root == PROC:
        raw = read(root / "pressure" / resource)
    return raw

def thread_samples(root):
    try:
        tasks = list((root / "task").iterdir())
    except OSError:
        return []
    out = []
    for task in tasks:
        if not task.name.isdecimal():
            continue
        stat = read(task / "stat")
        sched = read(task / "schedstat")
        if not stat or not sched or (right := stat.rfind(")")) < 0:
            continue
        fields = stat[right+2:].split()
        values = sched.split()
        if len(fields) < 20 or len(values) != 3:
            continue
        try:
            ticks = int(fields[19])
            counters = [int(value) for value in values]
        except ValueError:
            continue
        out.append({"tid":int(task.name), "start_ticks":ticks, "scheduler_ns":counters})
    return out

def layout_scope(root):
    try:
        cwd = Path(os.readlink(root / "cwd"))
    except OSError:
        return None
    if cwd.name != "workspace":
        return None
    if cwd.parent.name not in {"one-file", "three-file", "four-file"}:
        return None
    if cwd.parent.parent.name not in {"full-review", "deferred-review"}:
        return None
    return {"layout":cwd.parent.name, "scenario":cwd.parent.parent.name}

def process_samples():
    out = []
    for child in PROC.iterdir():
        if not child.name.isdecimal():
            continue
        stat = read(child / "stat")
        if not stat:
            continue
        left, right = stat.find("("), stat.rfind(")")
        if left < 0 or right < left or not stat[left+1:right].startswith("r2-offline-conv"):
            continue
        fields = stat[right+2:].split()
        if len(fields) < 20:
            continue
        sched = read(child / "schedstat")
        scope = layout_scope(child)
        out.append({"scope":scope, "threads":thread_samples(child) if scope else [], "pid":int(child.name), "start_ticks":int(fields[19]),
                    "state":fields[0], "user_ticks":int(fields[11]), "system_ticks":int(fields[12]),
                    "scheduler_ns":list(map(int,sched.split())) if sched else None})
    return out

out = Path(sys.argv[1])
interval = float(sys.argv[2]) if len(sys.argv) > 2 else 15.0
if not 0.1 <= interval <= 60:
    raise ValueError("invalid sample interval")
models = [line.split(":",1)[-1].strip() for line in (read(PROC/"cpuinfo") or "").splitlines()
          if line.startswith("model name")]
with out.open("x", buffering=1) as file:
    print(json.dumps({"kind":"host","schema":2,"platform":list(os.uname())[:1]+list(os.uname())[2:],
                      "affinity_cpus":len(os.sched_getaffinity(0)),
                      "clock_tick_hz":os.sysconf("SC_CLK_TCK"),
                      "cpu_models":sorted(set(models)),
                      "cpu_max":read(CGROUP/"cpu.max")}),file=file)
    while True:
        print(json.dumps({"kind":"sample","realtime_ns":time.time_ns(),"monotonic_ns":time.monotonic_ns(),
            "cpu_pressure":pressure(CGROUP,"cpu"),"io_pressure":pressure(CGROUP,"io"),
            "host_cpu_pressure":pressure(PROC,"cpu"),"host_io_pressure":pressure(PROC,"io"),
            "cpu_stat":read(CGROUP/"cpu.stat"),"cores":process_samples()}),file=file)
        if stopping:
            break
        until = time.monotonic()+interval
        while not stopping and time.monotonic() < until:
            time.sleep(min(0.2,max(0,until-time.monotonic())))
