"""Recompute non-overlapping owner timings from archived raw native logs."""
from collections import Counter
import json
from pathlib import Path
import sys

def reduction(lines):
    scopes = {}
    outcomes = Counter()
    roots = []
    pending = []
    last_unit = 0
    admits = Counter()
    prefixed = Counter()
    for line in lines:
        # The interactive shell writes its prompt without a newline.
        if line.startswith("R2> G08_"):
            prefixed[line.split()[1]] += 1
            line = line.removeprefix("R2> ")
        if line.startswith("G08_ADMITTED "):
            _, seq, index, status, credit, receipt, remaining = line.split()
            seq, index, status, credit, receipt, remaining = map(
                int, (seq, index, status, credit, receipt, remaining))
            assert last_unit < seq and 0 <= index < 32 and credit in (-1, 1)
            assert receipt > 0 and remaining == (32 if credit > 0 else 0)
            last_unit = seq
            admits[(receipt, status, credit)] += 1
        if not line.startswith("G08_OWNER "):
            continue
        _, name, *data = line.split()
        depth, semantic, resume, receipt, start, wall, cpu, child_wall, child_cpu = map(int, data)
        assert wall >= child_wall >= 0 and cpu >= child_cpu >= 0
        node = (name, depth, start, wall, cpu, child_wall, child_cpu)
        pending.append(node)
        if depth:
            continue
        assert name == "r2_ci_prepared_scheduler_extended"
        assert len(pending) == 1 or all(row[2] >= start and row[2] + row[3] <= start + wall for row in pending[:-1])
        total = [0, 0]
        # The logger emits children before parents. Match each node's logged
        # direct-child totals to the exact nested events before reducing.
        nodes = []
        for label, level, begin, elapsed, used, nested_wall, nested_cpu in pending:
            child = []
            while nodes and nodes[-1][0] > level:
                child.append(nodes.pop())
            assert all(e[0] == level+1 for e in child)
            assert sum(e[1] for e in child) == nested_wall
            assert sum(e[2] for e in child) == nested_cpu
            nodes.append((level, elapsed, used))
            total[0] += elapsed - nested_wall
            total[1] += used - nested_cpu
            values = scopes.setdefault(label, Counter())
            values.update(calls=1, inclusive_wall_ns=elapsed, inclusive_cpu_ns=used,
                          exclusive_wall_ns=elapsed-nested_wall, exclusive_cpu_ns=used-nested_cpu)
        assert nodes == [(0, wall, cpu)] and total == [wall, cpu]
        assert not roots or start >= roots[-1][0] + roots[-1][1]
        roots.append((start, wall, cpu))
        outcomes[(receipt, semantic, resume)] += 1
        pending = []
    assert not pending
    return {
        "scopes": scopes,
        "shell_prefixed_lines": prefixed,
        "owner_attempts": len(roots),
        "attempt_outcomes": [[*key, count] for key, count in sorted(outcomes.items())],
        "receipt_units": [[*key, count] for key, count in sorted(admits.items())],
        "root_wall_ns": sum(t[1] for t in roots),
        "root_cpu_ns": sum(t[2] for t in roots),
        "first_to_last_root_ns": roots[-1][0]+roots[-1][1]-roots[0][0] if roots else None,
    }

if __name__ == "__main__":
    trace = Path(sys.argv[1])
    with trace.open(errors="replace") as lines:
        result = reduction(lines)
    print(json.dumps(result, indent=2, sort_keys=True))
