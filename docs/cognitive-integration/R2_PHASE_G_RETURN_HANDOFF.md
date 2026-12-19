# R2-3PO Phase G return handoff

19 December 2026 · Audits 8750–8757

| Item | Checkpoint |
| --- | --- |
| Repository | `Xylin48/R2-3PO` |
| Branch | `phase-g/migration-resource-evaluation-2026-12-13` |
| Incoming outgoing-handoff commit | `93116fe9b42f4e975cd0c8198947256fc0c34ad8` |
| Latest executable source | `6ec2544c4d107605c9014ce0fed41b16cb65ec7a` |
| Confirmed defects repaired in the original ledger | **10/13** |
| Conditional findings dispositioned | **9/9** |
| Remaining source repairs | **E001, E003, E006**, each partial |
| Formal acceptance | 9/11 from the retained prior evidence, with G08/G11 open and G12 deferred |

Start with [error.txt](../../error.txt), whose original findings and file inventory remain intact. Read the latest repair sections before editing. [READ_FIRST](READ_FIRST.txt), the original five volumes and [PHASE_G_SOURCE_OBLIGATIONS.md](PHASE_G_SOURCE_OBLIGATIONS.md) remain the workbook authority. The [outgoing handoff](handoff.md) is the historical assignment for this pass. Verify the live branch tip before any change.

## Source repairs published

| Audit | Source commit | Ledger IDs |
| --- | --- | --- |
| 8750 | [`effdca46`](https://github.com/Xylin48/R2-3PO/commit/effdca4680b1418314c8526c52f4d25f1162396f) | E009, C008 |
| 8751 | [`b7c16407`](https://github.com/Xylin48/R2-3PO/commit/b7c16407c075ec72c0440c7267f84c3646e23580) | E004, C002, C003, C004, C006 |
| 8752 | [`5bf87196`](https://github.com/Xylin48/R2-3PO/commit/5bf87196e95b54559f9140fa6f0f29261512784d) | E010, C009 |
| 8753 | [`74acb420`](https://github.com/Xylin48/R2-3PO/commit/74acb42008500b79ff7483eabf6e077bec560a92) | E008 |
| 8754 | [`9178018c`](https://github.com/Xylin48/R2-3PO/commit/9178018c2d9da701f02097d4de670cf1927861f5) | C001, C005 |
| 8755 | [`7d5fbcec`](https://github.com/Xylin48/R2-3PO/commit/7d5fbcecf5056b829080e859244779e1133ec69d) | E012, partial E003 |
| 8756 | [`6ec2544c`](https://github.com/Xylin48/R2-3PO/commit/6ec2544c4d107605c9014ce0fed41b16cb65ec7a) | Partial E001, E006 |

- Native history and replay. `Log.c` preserves typed belief/continuity revisions under the event identity even on historical-only extraction. It checks exact replay metadata when retained, and learning replay now requires the original publication proof. `Log.h`, the compatibility history reader, the boundary catalogue and the native audit retain the new ownership contract.
- Scheduler and semantic parity. Original and single-file history retries no longer count as completed work. Original candidate admission distinguishes an existing thread from new creation. Selected payloads carry their binding into commit. Invalidated extended inventories retry and partial proof schemas fail closed. Offer and append both reject duplicate decisions for the same synthesis. Prepared and single-file eligibility still allow genuinely new synthesis.
- Native resource ownership. `r2_diary.c` and the scheduler use persisted primary-key windows for periodic link and mirror work, and preserve startup/manual full passes. Autonomous Memory ranks in exact 128-row pages across short read snapshots and yields on foreground work, stop, or epoch change. The result cache reuses only exact unchanged output within its size ceiling. Interactive launchers reserve the installation-directory inode across their shared lifecycle.
- Extended history. The workspace uses sparse, transaction-maintained review transitions to detect changed-and-returned reviews on the normal initialized path. Legacy, partially installed or historically edited workspaces use canonical fallback until initialization repairs the derived index. New or previously witnessed sealed deferrals carry their required-seal provenance. Pre-migration data missing its seal and its provenance remains historically ambiguous. Original-host terminal ACK concurrency was dispositioned under its supported sole destination owner.
- Partial work. Prepared reads perform one full proof of each unchanged owned snapshot. Retry publication repeats full rationale validation after insert only if any extra writes occurred. History/inventory triggers stamp each candidate once per ledger for the union of old/new source dependencies. The first projection proof, the first prior-deferral validation, and one write per distinct dependent candidate still grow with history or fanout.

## Resume with the three bounded-work repairs

1. **E003 — prior deferral authorization.** Start at `r2_ci_extended_rebuild.h::r2_ci_extended_rebuild_step_named_tx` and `r2_ci_extended_state.h::r2_ci_extended_deferred_scan_range_tx`. Connect exact rationale and required-seal validation to a bounded prefix producer, and bind completion to the thread, review, fence, complete ordinal range and a mutation witness covering rationale, seal and attribution. Trace original, prepared and one-file preflight and the shared retry publication. Cached structural disposition counts alone cannot authorize a retry. Preserve the Audit 8755 exact fallback when a trigger mutates prior data during append.
2. **E006 — source revision invalidation.** Follow `r2_ci_revision_apply_tx` into both revision epoch trigger programs and every history/inventory epoch reader. Design a bounded invalidation step with immediate rejection of stale authorizations while work is pending. Preserve candidate-local semantics, membership removal, owner/generation invalidation, DELETE/WAL restart, and the prepared projection replay. Keep older readers safe when a newer writer has stored deferred invalidation. Do not replace candidate-local invalidation with a global reset or assume the remaining distinct fanout is small.
3. **E001 — prepared projection currentness.** Follow `r2_ci_prepared_target_cursor_tx`, `r2_ci_prepared_current_tx`, open-state recovery, read/write callbacks, foreground's two native-separated snapshots and recurrent preflights. Define what can be carried forward as a verified prefix after append, what invalidates it, and how canonical row equality, schema, lineage and independent publication/ACK are proved at the next cut. Keep full historical verification on reopen/restore where required. No derived lock may span native or model I/O. The unchanged-snapshot optimization at Audit 8756 leaves the repeated first proof open.

## Verification boundary

Source was manually traced and checked with strict C syntax passes against the staged dependency snapshot for disabled, original, prepared and single-file configurations and affected native/scheduler fixtures. Python files received source syntax checks and the launcher received Bash syntax checking. These checks do not exercise SQL migration/trigger behavior, lock release, replay, deadlines, model quality, or native performance. No executable fixture, live launch, inference, workflow or final acceptance ran. The controller's existing local checkout had unrelated uncommitted work on a different branch; these commits were built from and published to the exact GitHub Phase G tip.

Leave final executable acceptance to the creator. When the remaining source proofs are complete, use the original ordinary and leak-enabled workloads and existing retained archives. Reconcile G08-A3/A4/A5 and G11-A3/A6/A7 using the [acceptance ledger](PHASE_G_ACCEPTANCE_CLOSURE.md) and original [native sequence](PHASE_G_NATIVE_HANDOFF.md). Preserve the candidate-only real-model packet, the failed paired comparisons and the fixed historical V40 baseline. The frozen comparator's archived context misses and effective-control mismatches remain separate from candidate correctness; any change to that methodology needs creator/workbook agreement.
