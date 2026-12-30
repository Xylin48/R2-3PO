# G08 rollback-only projection preview comparison

The source writer stages a new group and independently reads back the sealed event and span set. During the same source write transaction, the preview now consumes that authenticated result. The preview still runs the original typed replay against the target writer and checks final images and foreign keys before source commit. The target preview still rolls back. Actual projection publication and source acknowledgment remain separate owners with their original authentication.

| Scope | Revision or run |
|---|---|
| Deferred control | `46eae71a4760a7daeb4e247af809fb5140ec6532` |
| Two-header experimental source | `5b5cfbf148a7bd7fcd23face6babffe0d8f16742` |
| Hosted diagnostic wrapper | `edca5a20e44cc9fc85b7360885d6ac03044b5eb8` |
| Early deferred producer | [52668551266](https://github.com/Xylin48/R2-3PO/actions/runs/52668551266) |
| Independent archive reader | [52668948206](https://github.com/Xylin48/R2-3PO/actions/runs/52668948206) |

## Reproduce the local resource comparison

Place the exact control and experimental revisions in sibling `control` and `preview` directories beside `profile-benchmark.c` and `run-profile.py`. From their common parent run the commands below. Use a fresh directory for each comparison because each arm creates new databases.

```bash
for arm in control preview; do
  gcc -std=c11 -O2 -g -Wall -Wextra -Werror -I"$arm" \
    profile-benchmark.c -lsqlite3 -lcrypto -ljson-c -lm -o "profile-$arm"
done
python3 -B run-profile.py
```

The driver uses the original prepared evidence fixture to create the databases. It executes 240 native observations per arm and independently verifies every group seal and destination receipt, canonical rows, both integrity and foreign-key checks, and the final cut. Each journal mode runs separate uninstrumented and SQLite-profiled ABBA comparisons. [The local record](local-comparison.json) contains the original fixture outputs, per-arm timings and SQL totals. Local LeakSanitizer could not start in the traced sandbox. The hosted workload enables leak detection.

The hosted workload uses one common sealed seed per worker and opposite order across two workers. Both arms use 4,096 historical turns, 32 appended turns at 0.5-second intervals, the original 8192 context, four-second model interval, original prepared scheduler and scripted transport. Each arm stops at the first-pass assessment request for event 43. This diagnostic measures the early deferred path and earns zero original acceptance credit on its own.
