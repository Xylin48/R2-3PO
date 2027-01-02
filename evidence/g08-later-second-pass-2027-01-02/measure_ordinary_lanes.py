"""Run independent native lanes on two verified copies and attribute disjoint costs."""
from collections import defaultdict
import json
from pathlib import Path
import sys

from auth_second import authenticate
from partition_review_waits import rows
from read_second import verify_arm
from run_second import run, save


def totals(log, version):
    refresh = [row for row in rows(log, "G08_REFRESH") if row[2] == version]
    assert refresh and len(refresh) == refresh[-1][5] and refresh[0][3] == 0 and all(row[4] == row[3]+1 for row in refresh)
    first = refresh[0][0]
    gate = next(at for at, thread, result, cursor, size in rows(log, "G08_GATE_CURSOR")
                if at >= refresh[-1][0] and thread > 0 and result == 1 and cursor == size)
    units = rows(log, "G08_LANE")
    waits = rows(log, "G08_WAIT")
    assert all(left[3] <= right[0] for left, right in zip(units, units[1:]))
    assert all(left[1] <= right[0] for left, right in zip(waits, waits[1:]))
    counts = defaultdict(lambda: dict(count=0, elapsed_ns=0, cpu_ns=0, statuses={}))
    bracketed = 0
    for begin, dispatch, dispatched, end, cpu, cpu_dispatch, cpu_dispatched, cpu_end, outer, inner, status, extra in units:
        assert begin <= dispatch <= dispatched <= end and cpu <= cpu_dispatch <= cpu_dispatched <= cpu_end
        if begin < first or end > gate:
            continue
        bracketed += 1
        phases = (
            ("host-reservation-and-prechecks", dispatch-begin, cpu_dispatch-cpu),
            (f"dispatch-{outer}-metric-{inner}-extra-{extra}", dispatched-dispatch, cpu_dispatched-cpu_dispatch),
            ("host-post-dispatch-and-release", end-dispatched, cpu_end-cpu_dispatched),
        )
        for name, wall, thread in phases:
            slot = counts[name]
            slot["count"] += 1
            slot["elapsed_ns"] += wall
            slot["cpu_ns"] += thread
            slot["statuses"][status] = slot["statuses"].get(status, 0) + 1
    sleep = sum(max(0, min(gate, end) - max(first, begin)) for begin, end, _ in waits)
    attributed = sum(value["elapsed_ns"] for value in counts.values())
    assert bracketed > 0 and attributed+sleep <= gate-first
    return dict(version=version, units=bracketed, lanes=counts, actual_sleep_ns=sleep,
                window_ns=gate-first, other_ns=gate-first-sleep-attributed)


if __name__ == "__main__":
    root, raw, historical, later = (Path(arg).resolve() for arg in sys.argv[1:5])
    output = root / "evidence"
    cases = (("historical-observed", historical), ("later-observed", later))
    if sys.argv[6:] == ["later-only"]:
        cases = cases[1:]
    if sys.argv[5] == "produce":
        original, info = authenticate(raw, root / "input")
        save(output / "authenticated-input.json", info)
        failed = False
        for name, source in cases:
            try:
                run(output / name, name, source, original, info)
            except Exception:
                import traceback
                failure = traceback.format_exc()
                (output / f"{name}-failure.txt").write_text(failure)
                print(failure, flush=True)
                failed = True
        raise SystemExit(failed)
    assert sys.argv[5] == "verify"
    original, info = authenticate(raw, root / "independent-input")
    records = {}
    failures = {}
    for name, _ in cases:
        arm = output / name
        failure_path = output / f"{name}-failure.txt"
        if failure_path.is_file() or not (arm / "result.json").is_file():
            failures[name] = failure_path.read_text() if failure_path.is_file() else "Missing result.json"
            continue
        audit = verify_arm(arm, original, info)
        log = (arm / "native.log").read_text(errors="replace")
        versions = [row["version"] for row in audit["clocks"]["per_selection"] if row["complete"] and row["version"] in (101,102,103)]
        records[name] = dict(independently_verified=audit, refreshes=[totals(log, version) for version in versions])
    expected = [(101, 47, 65, 1, 1), (102, 48, 66, 1, 1), (103, 49, 67, 1, 1)]
    for name, result in records.items():
        if result["independently_verified"]["verified_new_assessments"] != expected:
            failures[name] = "Stopped without the three exact original bounded assessments"
        elif [item["version"] for item in result["refreshes"]][:3] != [101, 102, 103]:
            failures[name] = "Missing complete measured refresh for an accepted assessment"
    save(output / "ordinary-lane-readback.json", dict(arms=records, failures=failures))
    for name, failure in failures.items():
        print(f"{name}: {failure}", file=sys.stderr, flush=True)
    print(json.dumps({name:[(r["version"],r["units"],r["window_ns"],r["actual_sleep_ns"],r["other_ns"])
                            for r in arm["refreshes"]] for name,arm in records.items()}),flush=True)
    raise SystemExit(bool(failures))
