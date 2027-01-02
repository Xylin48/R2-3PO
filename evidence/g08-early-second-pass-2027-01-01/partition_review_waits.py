"""Partition observed scheduler wait across exact persisted review receipts."""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import sys
import zipfile

ARMS = (
    ("historical.zip", "historical-observed",
     "470fb57bd326ded10ba43009e8d8ccad30b717cdb2b3710f5b5be6960b4db35e"),
    ("pair.zip", "later-observed",
     "a1b8d8d391e6c5d75e07b5207d8981b58e63a12c849b18b1612446b10a8b2a0a"),
)


def rows(log, marker):
    return [tuple(map(int, line.split()[1:])) for line in log.splitlines()
            if line.startswith(marker + " ")]


def partition(archive, arm):
    log = archive.read(f"{arm}/native.log").decode(errors="replace")
    result = json.loads(archive.read(f"{arm}/result.json"))
    starts = rows(log, "G08_REASON_START")
    returns = rows(log, "G08_REASON_RETURN")
    commits = rows(log, "G08_REASON_COMMIT")
    refresh = rows(log, "G08_REFRESH")
    gates = rows(log, "G08_GATE_CURSOR")
    waits = rows(log, "G08_WAIT")
    assert len(starts) == len(returns) == len(commits) == 3
    assert all(left[1] <= right[0] for left, right in zip(waits, waits[1:]))
    assert all(end >= start and 0 < requested <= 1000 for start, end, requested in waits)

    phases = []
    previous = result["started_ns"]
    for receipt, ((attempt,), (returned, ok), (committed, _, _)) in enumerate(zip(starts, returns, commits), 61):
        batch = [row for row in refresh if row[2] == receipt]
        assert ok == 1 and batch and batch[0][3] == 0 and batch[-1][4:6] == (35, 35)
        first = batch[0][0]
        ready = next(at for at, thread, status, cursor, count in gates
                     if first <= at <= attempt and thread > 0 and status == 1 and cursor == count)
        assert previous <= first <= batch[-1][0] <= ready <= attempt <= returned <= committed
        phases.extend((receipt, label, low, high) for label, low, high in (
            ("before-first-source", previous, first),
            ("source-refresh-to-ready", first, ready),
            ("ready-to-reason", ready, attempt),
            ("model-call", attempt, returned),
            ("model-return-to-commit", returned, committed),
        ))
        previous = committed
    assert len({row[1] for row in commits}) == 1
    assert [row[2] for row in commits] == list(range(commits[0][2], commits[0][2] + 3))
    final_sample = next(json.loads(line)["at_ns"] for line in
                        archive.read(f"{arm}/samples.jsonl").decode().splitlines()
                        if json.loads(line)["second_pass"] >= 9)
    observed_stop = result["started_ns"] + final_sample
    assert observed_stop >= previous
    phases.append((63, "commit-to-external-observation", previous, observed_stop))

    report = []
    for receipt, phase, low, high in phases:
        bins = defaultdict(int)
        full = Counter()
        for start, end, requested in waits:
            overlap = max(0, min(end, high) - max(start, low))
            if overlap:
                bins[requested] += overlap
                if low <= start and end <= high:
                    full[requested] += 1
        sleep = sum(bins.values())
        assert sleep <= high - low
        report.append(dict(receipt=receipt, phase=phase, elapsed_ns=high-low,
                           sleep_ns=sleep, residual_ns=high-low-sleep,
                           sleep_ns_by_requested_ms=dict(bins), whole_waits_by_requested_ms=dict(full)))
    expected = sum(max(0, min(end, observed_stop) - max(start, result["started_ns"]))
                   for start, end, _ in waits)
    assert expected == sum(row["sleep_ns"] for row in report)
    totals = {}
    for row in report:
        aggregate = totals.setdefault(row["phase"], dict(elapsed_ns=0, sleep_ns=0, residual_ns=0))
        for key in aggregate:
            aggregate[key] += row[key]
    return dict(rows=report, totals=totals, observed_elapsed_ns=final_sample,
                whole_trace_requested_ms=sorted(Counter(row[2] for row in waits).items()),
                measured_wait_through_endpoint_ns=expected)


if __name__ == "__main__":
    directory = Path(sys.argv[1])
    report = {}
    for name, arm, expected in ARMS:
        archive = directory / name
        assert hashlib.sha256(archive.read_bytes()).hexdigest() == expected
        with zipfile.ZipFile(archive) as source:
            assert source.testzip() is None
            report[arm] = dict(archive_sha256=expected, **partition(source, arm))
    output = json.dumps(report, indent=2, sort_keys=True) + "\n"
    (directory / "scheduler-wait-partition.json").write_text(output)
    print(output, end="")
