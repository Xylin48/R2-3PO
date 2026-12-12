# R2-3PO Work Mode return handoff

December 12, 2026 · P5, Phase F of the Cognitive Integration workbook

## Where to resume

Continue on `audit/foreground-action-context-2026-12-04` in `Xylin48/R2-3PO`. The last verified production-code checkpoint with its audit record is `94f59b9fd4a746598b3c300a8f04926777d758c3`. Use the current branch tip for the closeout matrix and latest regression fixtures. The closeout workload changes tests and documentation. The code tested for the final repair fix is `98acbea194b0ad10085a92eeefe6fdeaecdbd1c4`. The worktree matched the remote branch and was clean before this document was written.

The supplied starting checkpoint was `3150f5ad912ec1bb405abbb07cfe8e1f756d308f`. There are 35 commits and 41 changed files from that checkpoint through `94f59b9`, including the intervening work through `f474482`. The latest slice comprises eight commits after `f474482`. Inspect the complete [branch comparison](https://github.com/Xylin48/R2-3PO/compare/3150f5ad912ec1bb405abbb07cfe8e1f756d308f...94f59b9fd4a746598b3c300a8f04926777d758c3) and the [implementation log](IMPLEMENTATION_LOG_CACHE.txt), especially audits 577–584. The branch and latest implementation logs supersede the older starting instructions in [WORK_MODE_HANDOFF_2026-12-10.md](WORK_MODE_HANDOFF_2026-12-10.md). Resume P5 closeout from the evidence below. Completed P0–P4 work and earlier P5 workloads should carry forward.

## What changed and where to look

| Commit | Change and source path |
| --- | --- |
| `70bcdf9` | `r2_ci_turn_feed.h` freezes each historical repair round at the final pending `(scan_id, native_id)`. Previously, gaps discovered later under the same active scan ID could keep extending the round. Restart retains the bounded visit. |
| `58aafee` | Records mixed-gap pressure, actual executable rollback, and production foreground overlap. |
| `8098869` | `Log.c` skips folding large native text when its literal bytes cannot match. Possible matches still use the exact original SQLite predicate. Differential tests checked output identities and ordering, including mixed case, Unicode, wildcard literals, and legacy NUL handling. |
| `1985984` | Records repeat foreground timings and production conversation verification in both modes. |
| `50a994d` | `r2_ci_scheduler_runtime.h` and `r2.c` keep a due intent and its selected history cursor when foreground work intervenes. The production worker carries its maintenance obligation across a yield. |
| `75dae63` | `r2_ci_reasoning_model.h` and `r2.c` distinguish interrupted input preparation from an invalid or stale selection. Partial input is freed. The selected concept survives a foreground interruption and the normal worker revalidates it on resume. |
| `98acbea` | `r2_ci_scheduler_runtime.h` obtains native Life Log bounds outside the index transaction. `r2_ci_turn_feed.h` rechecks them against the selected feed before advancing the repair bookmark. Unavailable, replaced, and rewound owners preserve that bookmark. An individual exact-row failure after valid bounds still allows the round to advance. |
| `94f59b9` | Records final integration, rollback, and sanitizer results. |

The latest slice also updates `tests/cognitive_reasoning_runtime.c`, `tests/cognitive_scheduler_runtime.c`, `tests/cognitive_turn_feed_runtime.c`, `tests/log_linked_retrieval_smoke.c`, and the cache implementation log.

### Invariants and migration

Native owners remain authoritative for original conversations, learned experiences, and revisions. Repair admits the exact original native ID through the existing consolidation queue and keeps the original episode identity. The logical workspace, queue, and index remain in their existing derived stores. The only new persistent field in the latest slice is nullable `ci_turn_gap_progress.through_native` in the index. Older executables can still update the original columns. The current reader validates a retained tuple bound before using it, and resumes a legacy bookmark with its existing visit position. The last repair fix introduces no additional migration.

Preserve R2's established startup prompt, model selection, native action owners, and existing cadence. Keep the work on this audit branch. Main, default activation, physical deployment, Alternate Self Lab, and Living Colors remain outside this assignment.

## Verification actually run

The session used GCC 15.2.0 and Python 3.14.4. The SQLite library reported by Python was 3.46.1. Builds and fixtures used disposable stores. No live database was used for backup, migration, or rollback testing.

| Scope | Command or fixture | Result and limits |
| --- | --- | --- |
| Strict production builds | `make -j2 COGNITIVE=1 TARGET=/tmp/r2-p5-gap-source-cognitive` and `make -j2 COGNITIVE=0 TARGET=/tmp/r2-p5-gap-source-legacy` | Both exited 0 at `98acbea`. Its disabled binary matched the tested `75dae63` disabled binary byte for byte. |
| Native cognitive suite | `python3 tests/run_cognitive_runtime.py --timeout 300` | 44/44 at `98acbea`, exit 0. |
| Instrumented native suite | `tests/run_cognitive_runtime.py --sanitize --timeout 360` through a local Python launcher overriding the runner's child `ASAN_OPTIONS` to `detect_leaks=0:halt_on_error=1` | 44/44 with ASan and UBSan at `98acbea`, exit 0. Leak inspection is unverified. An earlier parallel run at `50a994d` exceeded a 120-second test limit on extended semantic review. The isolated rerun passed within 300 seconds. |
| Production HTTP, enabled and disabled | `R2_TEST_COGNITIVE=1 python3 tests/r2_offline_conversation_integration.py` at `98acbea` and `R2_TEST_COGNITIVE=0 python3 tests/r2_offline_conversation_integration.py` at `75dae63` | Both exited 0. Twelve exact exchanges survived restarts across 2048, 4096, 8192, and 16384 context tokens. The endpoint used scripted responses over the normal HTTP transport. |
| Native inference and recall | `tests/inference_request_runtime.c`, `tests/context_records_runtime.c`, `tests/recall_reflection_runtime.c` | Each compiled and exited 0. The fixtures covered complete context assembly, required-source failure, and linked recall across restart. |
| Production concept return | Disposable core with a test-only delay after the first source copy, normal foreground request path, and a scripted HTTP model response | The typed turn interrupted preparation. The same selection resumed and committed checkpoint 2 and one classification for native ID 13, revision 1. Both exact source identities and the receipt survived restart. The delay and trace markers were used only in the disposable build. |
| Whole-owner outage pressure | File-backed scheduler with 20 injected bounds failures, one exact-source outage, a rejected destination checkpoint, restart, and 16 concurrent appends | 2,016 distinct episodes, 2,016 jobs, and 128 repairs in 40,195 scheduler calls. Failed bounds caused zero index writes or bookmark movement. The 2,304-call unchanged window caused zero queue writes. |
| Foreground-preemption pressure | File-backed run with 13,830 injected interruptions across all six intent lanes | Each lane received 1,159–1,161 opportunities. 2,016 episodes and jobs and 128 repairs survived. ASan/UBSan passed with leak inspection disabled. |
| Actual executable rollback | `f474482` and `98acbea` alternated on the same disposable workspace | The older executable advanced the migrated row. The current core repaired the original oversized turn and wrote one receipt. The older core then reopened the repaired stores and accepted another conversation. |
| Backup and restore | SQLite backup of four quiescent disposable stores after the mixed workload | All 2,016 archived user/assistant pairs matched by native ID and bytes on restore. Integrity and foreign-key checks passed. Sixteen warm scheduler opens averaged 10.07 ms. The restored queue recorded zero writes across 512 unchanged opportunities. |
| Exploratory recall timing | Native Life Log search of 32 MiB of nonmatching fields, then separate production foreground overlap runs | Mean owner-only query time fell from 96.07 to 27.92 ms. Separate scripted overlap runs measured p95 of 806.2 and 350.3 ms with 30 and 28 replies, respectively. Those trials do not establish live inference latency or a controlled topology comparison. |

The committed native scheduler fixture reproduces the skipped repair visit against `75dae63` in `repair_historical_gap`. The implemented fix also covers replacement and rewind. The earlier reasoning fixture reproduced the ambiguous interruption result against `50a994d`. For diagnostics, the latest scratch logs used `/tmp/r2-p5-gap-source-{native,san,http,pressure,switch}.log`, `/tmp/r2-p5-production-preemption.log`, and `/tmp/r2-p5-disposable-backup.log`. Scratch paths are optional evidence if still present. The committed log is the durable record.

## P5 acceptance cross-reference

This cross-reference records the highest exercised level for each listed scope under Volume III §10. **Covered** means there is executable evidence for the stated scope. **Partial** identifies the remaining assertion or test condition. **Open** means this review found no matching execution. The case IDs refer to Volume III §11, Volume IV §13, and Volume V §10. Audit numbers refer to [IMPLEMENTATION_LOG_CACHE.txt](IMPLEMENTATION_LOG_CACHE.txt) unless otherwise indicated. The cited tests are the reusable entry points.

### Volume III

| Cases | Verdict and evidence |
| --- | --- |
| CI-01 | **Covered, L4.** `preserve_immediate_followup_after_restart` checks one planner request and one answer request, with the exact previous exchange and latest user turn in order. |
| CI-02 | **Partial, L4.** The offline suite covers long original archives, oversized turns, small contexts, replies, and restart continuity. Its 12-turn sample runs across restarts. Still exercise a single uninterrupted mixed-topic sequence with corrections and earlier antecedents. |
| CI-03 | **Partial, L3.** `cognitive_episode_runtime.c` resolves two byte-identical conversations by distinct episode and native IDs after reopen, with their different exact UTC timestamps. A time-filtered retrieval query remains unverified. |
| CI-04 | **Partial, L3.** `cognitive_candidate_runtime.c` deduplicates a native turn and its conversation index mirror. The original-to-diary/memory mirror and reward-accounting scenario still needs its own test. |
| CI-05–06 | **Covered at the tested owner scope, L3.** `log_linked_retrieval_smoke.c` and `cognitive_association_runtime.c` cover bounded overlap and directed traversal. Cross-owner overlap at the quota boundary remains a separate assertion. |
| CI-07 | **Covered for historical turn completion, L3/L4.** Repair publishes the original native ID once and preserves its episode. Audits 578, 582–584. |
| CI-08 | **Partial, L3.** `cognitive_activity_runtime.c` retains two simultaneously active sessions with similar activity identity. Still verify the ambiguous overlap is explicitly represented when both are surfaced. |
| CI-09 | **Covered, L4.** `recall_archived_vision_without_live_input` checks a seeded native camera description after restart, under the historical heading with its source and timestamp. Isolated 2048-token runs passed in both modes. An accumulated-history 2048-token run omitted the visual section and reported incomplete retrieval, so repeat that compact-budget case as part of CI-02. The answer used the text model, with no live image, observation flag, or vision inference call. Both build modes exercised this case. |
| CI-10 | **Covered, L4.** Audit 569 and the earlier V37 evidence show a real native conflicting turn reaching the interpretation state consumed at the next answer request. Original history remains. |
| CI-11 | **Partial, L3/L4.** The offline Imagination and restart paths preserve a genuine hypothetical branch. The complete before-and-after trial/reward accounting through a later actual observation remains to verify. |
| CI-12–14 | **Covered for the exercised native paths, L3.** `cognitive_prospective_runtime.c`, `cognitive_scheduler_runtime.c`, and `cognitive_reasoning_runtime.c` cover checkpoint reconsideration, interruption before/after durable receipt, idempotent acknowledgement, and mismatched revisions. |
| CI-15 | **Covered for the exercised owners, L3/L4.** `cognitive_episode_runtime.c`, scoped evidence fixtures, and audits 574–576, 583 distinguish missing, unavailable, malformed, replaced, or oversized data from valid historical evidence. |
| CI-16–17 | **Covered in isolated workloads, L3/L4.** Audits 570, 578, 580 and 583 include live fixture writes, corrections, scheduler faults and process restart. The timed foreground runs used scripted replies. |
| CI-18 | **Open.** Compare actual planner calls or database operations before and after a familiar integrated query while checking evidence accuracy. Existing adopted-relation delivery and recall latency alone do not establish the required comparison. |
| CI-19 | **Partial, L4.** The production fixture shows direct-source recall when the optional index is unavailable or a cue fails. Add a deliberately novel ambiguous question and verify its fallback/coverage semantics. |
| CI-20 | **Open.** Run description-only and independently verified practice scenarios through the same procedural owner. |
| CI-21 | **Covered for the verified version pair, L3/L4.** Both strict builds, native tests and production HTTP modes passed. Actual old/current/old executable rollback used one disposable workspace. See audits 582–584 for exact revisions. |
| CI-22–23 | **Open.** Controlled topology comparison and authorized real-host acceptance. |

### Volume IV

| Cases | Verdict and evidence |
| --- | --- |
| A01–05 | **Covered at fixture scope, L3/L4.** Audits 559, 565 and 584, evidence identity tests, and fresh/legacy startup cases in the offline production suite cover owner data, optional initialization, exact keys, replay, and distinct repeated turns. |
| A06–08 | **Covered for the exercised lineage, L3.** Candidate, revision, workspace and scoped owner fixtures cover mirrored roots, invalidated revisions, and observable availability states. |
| A09–11 | **Covered in disposable operations, L3.** Audits 562–570 and 583 exercise commit/ack boundaries, interrupted backfill, concurrent writers and continued scheduler progress. |
| A12–14 | **Partial, L2/L3.** Workspace, handoff and thread fixtures cover bounded capacity and durable checkpoint revalidation. Close the combined eviction/restart and stale-worker-versus-newer-foreground scenarios explicitly before declaring these three cases passed. |
| A15–16 | **Covered, L4.** The production offline fixture sends the exact antecedent and uses an older cue beside recent context. Audits 572–574. |
| A17 | **Partial, L3.** Native attention and knowledge-attention fixtures distinguish evidence/eligibility states. The goal-varying foreground comparison remains open. |
| A18–20 | **Covered in the tested paths, L3/L4.** Prospective/trigger restart fixtures and the production Hands receipt recovery scenario cover current conditions, cancellation, and one accepted action result through interrupted acknowledgement. |
| A21–22 | **Covered at native and scripted-model scope, L3/L4.** Phase E log and audits 569, 582 cover attributed evidence, corrected interpretation, and explicit proposal/receipt boundaries. |
| A23–24 | **Partial, L3.** Candidate lineage and comparison fixtures verify distinct roots and replay of mirrors. A controlled comparison of different experience sequences and full recall/reflection accounting still need their own executions. |
| A25–26 | **Covered at production fixture scope, L4.** Startup identity, text model requests, historical-only camera recall and optional-index failure isolation were exercised. Audit 558 also ran the separate scripted vision request route. Physical peripherals remain open. |
| A27–29 | **Covered for tested version pair and isolated shutdowns, L3/L4.** Audits 578–584 and offline tests cover rollback, mixed pressure and foreground/worker cancellation. The standalone TV service fixture previously reached readiness but its Unix socket was blocked by the environment before the VCR assertions. |
| A30 | **Open.** Long-duration, authorized host acceptance. |

### Volume V

| Cases | Verdict and evidence |
| --- | --- |
| V01–06, V10–16 | **Covered at tested native scope, L3.** Extended inventory, cumulative review and extended semantic fixtures exercise the 53-root catalog, endpoint/mirror identity, epoch and revision fences, missing or unavailable roots, durable traversal, and separate assessment categories. |
| V07–09 | **Partial, L3/L4.** Native oversized and missing inputs, interrupted preparation and parser rejection are exercised. Explicitly pair budget omission and an actual model decline with subsequent later-root fairness to close this group. |
| V17–21, V23, V25–26 | **Covered at tested native scope, L3.** Extended semantic fixture tests slot/operation validation, rollback, 53-root linked synthesis, old assessment/attribution mutations, and durable full-chain audit restart/invalidation. |
| V22, V24, V27–29 | **Partial, L3.** Extended semantic and cumulative fixtures exercise exact chains, incomplete synthesis and adoption fences. Verify each separate mutation (ordinal/root and predecessor/page), optional budget omission, and the explicit no-adoption/contradiction outcomes against the workbook's exact conditions. |
| V30–35 | **Covered at tested native scope, L3.** Extended semantic and knowledge fixtures cover accepted adoption, staged transfer, destination ownership, stale/temporarily unavailable source, and replay after failed acknowledgement. See audits 553 and 569 for separate production request evidence on adopted-relation retrieval. |
| V36–39 | **Covered for tested evidence and version pairs, L3/L4.** Audits 553, 569, 574, 582 and 584 cover consumption and dispute of an adopted relation, disabled/optional-index behavior, exact native identity and executable rollback. |
| V40 | **Covered in synthetic pressure, L3/L4.** Thousands of turns, six intent lanes under contention, mixed gap repair and production foreground overlap were exercised. Live performance and overnight acceptance remain open. |

**Reproduction for the next compact-context investigation.** In `tests/r2_offline_conversation_integration.py`, call `recall_archived_vision_without_live_input(binary, workspace, url, 2048)` at its existing late-suite location. The sparse 2048-token fixture admitted the exact historical row. The populated 2048-token fixture retained the exact question and incomplete-retrieval notice but omitted the targeted visual row. Start with `r2_collect_visual_messages`, then inspect the per-source queue, reservations and omissions in `r2_compact_foreground_chat` and `r2_select_compact_retrieval`. Measure the bytes charged to the requested visual record, the retained prior exchange and the competing retrieval sections before changing priority. Preserve complete records and the exact user turn.

The highest-priority remaining software evidence is CI-02/CI-19 using one production HTTP fixture, including historical visual recall under a crowded compact budget, CI-18 with measured repeated-query comparison, and the explicit cache eviction/stale-worker cases A12–A14. Keep CI-20's procedural experiment scoped to the existing owner. Review the partially covered Volume V cases against the actual assertions before adding a new fixture. Retain CI-22/G8 and CI-23/A30/G9 as Phase G and host work.

**Final closeout reruns.** The updated native suite passed 44/44. The strengthened CI-03 fixture passed under ASan/UBSan with leak inspection disabled. Full production HTTP runs passed with cognitive integration enabled and disabled, including the new populated-workspace CI-09 assertion at 8192 tokens. See audit 585.

## Remaining work in dependency order

1. **Close out P5 against the workbook.** Use the cross-reference above to execute the highest-priority partial and open software cases. The latest repairs cover III CI-07/CI-16/CI-17/CI-21, IV A09/A10/A15/A27/A28, and V33/V38/V39/V40 at the scopes described in audits 577–584. Mark any case without executable evidence as open and run its smallest representative native or production fixture. No unresolved regression was demonstrated by the final runs. The remaining assertions and unexecuted cases stay open before P5 closeout.
2. **Continue Phase G resource and migration work on disposable stores.** Follow Volume III §§09 and 12 and Volume V §09. Reuse one corpus, identical configuration, and reproducible cold/warm trials. Record latency, resource use, WAL growth, exact recall, recovery, and backlog. The evidence supports the tested rollback pair and a quiescent SQLite restore. A general release migration, disk-pressure acceptance, and controlled topology comparison remain open. Keep the current production layout while collecting comparable evidence.
3. **Reserve the final host gates for a separately authorized run.** Real Llama and Qwen responses, GPU scheduling, microphone/camera/TV behavior, and sustained operation on R2's machine remain unverified. The scripted tests establish request construction, transport, and persistence. G8 controlled topology comparison and G9 authorized host acceptance remain open. Do not infer deployment readiness from the fixture results.
