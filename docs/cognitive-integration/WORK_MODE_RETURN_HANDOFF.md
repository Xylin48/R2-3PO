# R2-3PO Work Mode return handoff

December 13, 2026 · P5, Phase F

Continue `Xylin48/R2-3PO` on `audit/foreground-action-context-2026-12-04`.
The tested production checkpoint is `84b715149848585470ffb4e98d9d0eb38950eb1a` (Audit 665). Audit 667 is recorded at `c70ab6d9033dfeb6d7fc34d2f8477e0c60ef5068`. Resolve the current branch ref before editing. The workload started at `5dedcf16370f07d22316efa29c7eeab077ee4824` (Audit 662). Follow the [implementation log](IMPLEMENTATION_LOG_CACHE.txt) through Audit 667 and the five volumes described in [READ_FIRST.txt](READ_FIRST.txt). This file is the current return handoff.

**Resume at P5 Phase F, Volume V V40.** The executable compatibility matrix passed all eight transitions, and the exact dispute follow-up consolidated after restart. The 4,096-history executable workload still needs a controlled drain and contention comparison before Phase G.

## Changes and ownership

| Audit | Commit | Files and result |
| --- | --- | --- |
| 663 | `f2d9e782e7a043f4f261b01c0f9864d538cf6c62` | `r2_ci_formation_result.h`, `r2_ci_scheduler_runtime.h`, `r2_ci_formation_queue.h`, and `tests/cognitive_formation_runtime.c`. Bind native formation observations and publication to the original target and journal. Check coordinator identity between operations and verify the exact queue acknowledgment inside its transaction. A committed result survives interrupted acknowledgment and is replayed once. |
| 664 | `cc82e08bb4caf8f693d57a51b7d14365d71e36fb` | `r2_ci_formation_result.h` and `tests/cognitive_formation_runtime.c`. Reject an observation older than the one supplied to inference even when the source digest matches. Verify both original observation receipts and quote spans after candidate and cue writes. |
| 665 | `84b715149848585470ffb4e98d9d0eb38950eb1a` | `r2.c`. Keep the complete smaller historical Life Log row when an oversized neighbor is skipped at a 2,048-token window. When the current message has no antecedent contributing cues, give its final literal subject a slot in the initial provider search. The planner and exact original dialogue remain in the request path. |

The formation patch is additive at the API level. Standalone callers can continue with target-only checks. These changes touch no native schema, permanent owner records, startup prompt, model routing, or hardware.

## Checkout, compiler and environment

The existing local checkout was older, diverged, and contained five pre-existing edits. It was preserved. The full audit tree was reconstructed in a separate checkout, matching all 377 tracked blob hashes and modes. The starting commit and the exact compatibility baseline `d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc` were also reconstructed as Git objects, allowing the unmodified compatibility runner to use `git archive`.

Direct `git ls-remote https://github.com/Xylin48/R2-3PO.git` failed with `Could not resolve host: github.com`. GitHub connector reads and fast-forward updates worked. Daybreak reported access denied for the workspace. Shell `AF_INET` socket creation separately returned `EPERM`. The current environment had GCC 15.2.0, SQLite 3.46.1, OpenSSL 3.5.5, json-c 0.18, PulseAudio and libpulse-simple 17.0, and libcurl 8.18.0. Both Makefile targets linked successfully.

## Executed evidence

| Scope | Result |
| --- | --- |
| `make COGNITIVE=0 TARGET=r2` and `make COGNITIVE=1 TARGET=r2-cognitive` | Both passed on the starting code and again at Audits 664 and 665. |
| `python3 tests/run_cognitive_runtime.py` | 47/48 at Audit 662 and again at Audit 663. The extended semantic fixture exceeded the default 120 seconds. The four Audit 661–662 regressions all passed, including strict and ASan/UBSan reruns against Audit 665. An independent optimized build of the complete, unchanged extended semantic fixture passed all 11 scenarios on the starting tree in 401.36 seconds. |
| `python3 tests/run_cognitive_runtime.py --sanitize` | Default run hit LeakSanitizer initialization failure for 47 fixtures and exceeded 120 seconds on the extended semantic fixture. Rerunning with `LSAN_OPTIONS=detect_leaks=0` kept ASan/UBSan and passed 47/48 with the same timeout. |
| Formation and dependent lanes | Both production fixes reproduced baseline assertion failures before being applied. Final strict and ASan/UBSan formation checks passed. Scheduler, concept continuation, reasoning, attention and recurrent coordinator also ran under ASan/UBSan after Audit 663. |
| Native extended adoption and feedback | The existing scenario 1 body completed in both strict and ASan/UBSan builds against Audit 665. Exact later native recall found the adopted result through a crowded cue list. A new contradictory native turn reached formation, selected reasoning input and classification delivery. Acknowledgment interruption and restart preserved the original attribution and produced one disputed result. This test uses an isolated SQLite native owner and scripted reasoning decisions. |
| Real request serialization and legacy Life Log | The complete wrapped-libcurl `tests/inference_request_runtime.c` fixture passed in both build modes after Audit 665. This exercises real context admission, exact evidence and reply handling with scripted responses. The Life Log legacy migration fixture passed, including injected migration failure, preservation and writable reopen. |
| Component compatibility | Five exact old/new pending-operation scenarios passed on the starting tree, including accepted, copied, verified and old/new acknowledgment after publication. Both strict and ASan/UBSan runs passed with leak checking disabled on the latter. |
| Native mixed workloads | Coordinator fixture cleared 4,256 episodes and 4,259 receipts across 4,096 historical turns, 128 appended turns, 32 foreground turns and three corrections. It retained three old revisions and reconciled three affected threads. Under shared load it used 10.68 s user CPU, 1.27 s system CPU and 13,400 KiB peak RSS. The scheduler fixture separately acknowledged 528 turns through its sustained backfill case. |
| Knowledge discovery and observer checks | 960 exact discovery comparisons passed, with 12 times fewer statement prepares in the batched variant. All 39 Python progress, oracle and classification-history tests passed. |

The standard V38/V39 compatibility driver built all four combinations of old/new and enabled/disabled, then stopped at loopback setup. The standard V36/V37 and V40 model fixtures also stopped there. The file-transport executions below use the real R2 binaries with the existing scripted model handler.

## Sustained executable workload

The 4,096-history file-transport run used 32 foreground turns, 128 concurrent appended rows, 8,192 context tokens, normal reflection cadence, ordinary restart and a 180-second live drain period. All 32 append transactions overlapped an observed foreground window in each mode. The runner exited 2. At the last live sample, the full backlog had not drained. Final verified counts after normal shutdown were 79/4,096 historical, 70/128 appended and 17/32 foreground. The historical scan was at 101/4,119 native IDs. Distinct newer and older cohorts made progress within the same trial.

| One 32-turn trial per mode | Cognitive disabled | Cognitive enabled |
| --- | ---: | ---: |
| Foreground polling p50 / p95 | 104.2 / 206.8 ms | 156.9 / 307.7 ms |
| Native topic selection p50 / p95 | 62.5 / 171 ms | 105 / 245 ms |
| Relation lookup p50 / p95 | 0 / 0 ms | 6 / 11 ms |
| CPU through the last foreground checkpoint | 1.52 s | 2.07 s |
| Peak RSS through the last foreground checkpoint | 22,648 KiB | 27,032 KiB |
| SQLite footprint at turn 4 → 32, including sidecars | 3,221,744 → 6,043,944 bytes | 4,290,632 → 6,980,992 bytes |
| Restart to ready marker | 155.0 ms | 156.0 ms |
| Median answer input text | 21,248 bytes | 21,238 bytes |

The enabled restart process used 1.58 CPU seconds and reached 24,856 KiB peak RSS in the drain period. Shutdown took roughly 2.8–2.9 seconds. Shared-host load, polling and mocked model transport affect timing. These numbers are scoped to the run and do not establish a performance threshold or real-model latency. Prioritize tracing the source and maintenance lane reports and comparing observer load before adjusting budgets.

A second file-transport run used 96 historical, 16 appended and eight foreground turns. All 120 completed while the restarted process was running. The last historical receipt appeared 111.6 seconds into the observation, with the appended and foreground cohorts complete at 38.1 and 41.0 seconds. The diagnostic trace recorded five `SQLITE_BUSY` returns at `COMMIT` on the cognitive index. The small run recovered and drained. The large run's aggregate throughput limit still needs a controlled comparison before changing journal mode, sleep cadence or allocation policy.

Latest verification also ran the 11 unchanged extended semantic scenario bodies separately against Audit 665 using the existing split driver. All 11 passed ASan/UBSan with leak detection disabled. Four source-level smoke checks for associative retrieval, context wiring, cache and Life Log deduplication passed.

## Executable acceptance checkpoint

| Workbook gate | Verified outcome |
| --- | --- |
| V36 · Recall of an adopted relation | Passed the real-executable request assertions using scripted inference. The active extended result carried its original endpoint and interpretation into the crowded foreground request. |
| V37 · Later contradiction and dispute | The 1,024-history run and both 96-history runs reached the disputed interpretation and preserved the prior evidence. All three exceeded their final foreground-consolidation windows. The retained run's exact final turn consolidated after restart at ordinary cadence. Continuous completion within the original window remains open. |
| V38/V39 · Disabled mode, upgrade, rollback and re-upgrade | **8/8 executable transitions passed** between `d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc` and `84b715149848585470ffb4e98d9d0eb38950eb1a`. All enabled transitions consolidated their marker. At the final transition, native ID 175, the fixture retained 16 exact conversation rows, three derived identities and 15 receipts. It preserved the legacy diary, eight explicit linked diaries and eight exact native writes. Disabled transitions passed the derived-file byte comparison. |
| V40 · Sustained native history and foreground work | All 120 records drained live in the small normal-cadence run. The 4,096-history run still had work after the 180-second live window. The timing and resource observations above are a baseline for the next controlled comparison. |
| Phase G · Migration and resource evaluation | Start after the Phase F drain and contention checks. The executable rollback matrix is evidence for the migration work. Coordinated backup and restore, first install, interrupted startup, free-space conditions, physical layout comparisons and real-host acceptance are still open. |

### Exact turn recovery

The retained 96-history case delivered native contradiction 310 as formation offer 10 against endpoint 1. Its post-dispute follow-up was committed Life Log event 377 and registered as present. Event 377 had neither a job nor a receipt when the run ended. The historical cursor was 304/517. Contradiction 310 already had an acknowledged episode.

A separately rebuilt Audit 665 executable used the ordinary 900-second cadence and disposable copies of those stores, with no new foreground input. It acknowledged 377 into episode 179 **64.3 seconds after readiness** and shut down normally at cursor 381/517. All 179 native conversation rows, the native generation and the original durable history matched. The native, queue, workspace and index stores passed integrity and foreign-key checks.

The code trace follows `post_turn_scheduler` through the disposable recent-turn reader, the recurrent source lane and the durable scan checkpoint. The latter examines one native Life Log row per visit. The recent window starts beyond the persisted scan cutoff. With the follow-up inside that captured interval, it waited for the durable cursor. There were 186 non-conversation events and 14 conversation turns between an earlier cursor sample at 177 and event 377. Accelerated reflection generated intervening events during the fixture. The trace establishes the wait location, while the relative cost of observer locks, cadence and scheduler lanes remains unmeasured.

A second 96-history run used boundary 4, a crowded cue, two foreground turns in its second phase and a 200-second condition window. It delivered contradiction 288 as offer 6 against endpoint 1 and presented the disputed result on the final query. At exit 1, native 367 was committed and registered but had no queue job or receipt. The historical cursor was 321/507 and contradiction 288 was already acknowledged in episode 96. The replay reproduces the same admission delay. Its log is `/tmp/r2-return.nmhJ1e/feedback.log` and the retained fixture is `/tmp/r2-mixed-extended-xkj2ns_h`.

## Resume from here

1. Resolve the branch and verify the source checkpoint. Read the latest cache-log entries and the Volume V acceptance cases. More recent source changes require re-running affected checks. Preserve the older diverged local checkout and its five existing edits.
2. Start with V40. Reuse the exact 4,096 historical / 128 concurrent append / 32 foreground corpus at context 8,192. Compare repeated quiet and controlled-observer trials, keeping the normal cadence and exact source identities. Capture native IDs at admission, destination publication and acknowledgment, and record lock/failure and yield reports. For the V37 final turn, measure admission delay separately from publish-to-acknowledgment time while preserving the original adoption and new contradiction.
3. Prefer the standard HTTP fixtures in a socket-capable Work Mode session. Direct Git currently fails with `Could not resolve host: github.com`; the connector can read and fast-forward the branch. If needed, reconstruct and verify the exact trees and run the original Git-archive drivers. Loopback socket creation on this host independently failed with `EPERM`. The temporary filesystem model harness under `/tmp/r2-a665-ipc.woQWe7` ran actual R2 binaries with scripted model requests. HTTP remains a separate acceptance check.
4. The previous successful V38/V39 output is `/tmp/r2-a665-ipc.woQWe7/run-2.log`. The small feedback failure is in the same directory as `extended-small.log`, with disposable stores in `/tmp/r2-mixed-extended-51e57p2s`. Exact restart recovery is recorded in `/tmp/r2-return.nmhJ1e/trace-feedback.log`. Treat these temporary paths as leads. Audit 667 preserves the result on the branch.
5. Once the disputed follow-up and sustained drain are characterized, start Phase G on disposable legacy stores. Preserve the original startup prompt, text/vision split, foreground semantics and native owners. Keep all work on the audit branch. Physical deployment, main, Alternate Self Lab and Living Colors remain out of scope.
