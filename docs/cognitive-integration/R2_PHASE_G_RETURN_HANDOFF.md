# R2-3PO Phase G return handoff

19 December 2026 · Audits 8750–8759

| Item | Checkpoint |
| --- | --- |
| Repository | `Xylin48/R2-3PO` |
| Branch | `phase-g/migration-resource-evaluation-2026-12-13` |
| Incoming outgoing-handoff commit | `93116fe9b42f4e975cd0c8198947256fc0c34ad8` |
| Source checkpoint for this handoff | `4c9069685fa45a1053aea3b937cd659f25d22eb3` |
| Confirmed defects repaired in the original ledger | **11/13** |
| Conditional findings dispositioned | **9/9** |
| Remaining source repairs | **E001 and E006**, both partial |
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
| 8758 | [`51ca5e77`](https://github.com/Xylin48/R2-3PO/commit/51ca5e77ced150a490b5339053053f9570b31033) | E003 source repair |
| 8759 | [`4c906968`](https://github.com/Xylin48/R2-3PO/commit/4c9069685fa45a1053aea3b937cd659f25d22eb3) | Partial E001 |

- Native history and replay. `Log.c` preserves typed belief/continuity revisions under the event identity even on historical-only extraction. It checks exact replay metadata when retained, and learning replay now requires the original publication proof. `Log.h`, the compatibility history reader, the boundary catalogue and the native audit retain the new ownership contract.
- Scheduler and semantic parity. Original and single-file history retries no longer count as completed work. Original candidate admission distinguishes an existing thread from new creation. Selected payloads carry their binding into commit. Invalidated extended inventories retry and partial proof schemas fail closed. Offer and append both reject duplicate decisions for the same synthesis. Prepared and single-file eligibility still allow genuinely new synthesis.
- Native resource ownership. `r2_diary.c` and the scheduler use persisted primary-key windows for periodic link and mirror work, and preserve startup/manual full passes. Autonomous Memory ranks in exact 128-row pages across short read snapshots and yields on foreground work, stop, or epoch change. The result cache reuses only exact unchanged output within its size ceiling. Interactive launchers reserve the installation-directory inode across their shared lifecycle.
- Extended history. The workspace uses sparse, transaction-maintained review transitions to detect changed-and-returned reviews on the normal initialized path. Legacy, partially installed or historically edited workspaces use canonical fallback until initialization repairs the derived index. New or previously witnessed sealed deferrals carry their required-seal provenance. Pre-migration data missing its seal and its provenance remains historically ambiguous. Original-host terminal ACK concurrency was dispositioned under its supported sole destination owner.
- Exact prior deferral authorization. The original, prepared and single-file selection paths now use the same checked ordinal ranges in the existing bounded rebuild. `r2_ci_extended_state.h::r2_ci_extended_deferred_scan_range_tx` checks rationale bytes and required seals before advancing proof. `r2_ci_extended_progress_cache.h` changes the cache scope so pre-8758 structural-only proofs cannot authorize retry. The shared `r2_ci_extended_retry_append_named_tx` rechecks the verified progress in its write transaction and rolls back when the marker has ancillary writes. The legacy cold read still verifies the complete selected prefix. No final executable result is attributed to E003.
- Prepared projection delivery. `r2_ci_prepared_delivery.h::r2_ci_prepared_ack_next` reuses the pinned target receipt and canonical row proof after the final source ACK when that cursor row is the single write. It checks the exact ACK cursor and unchanged source head, keeps the target read snapshot and source write reservation, and repeats the complete current-cut proof when the write count or transaction check fails. First proofs on fresh snapshots and knowledge post-apply verification still traverse history.
- Revision invalidation. The history and inventory update triggers stamp each candidate once per ledger across the union of old and new source dependencies. Work still grows with distinct dependents.

## Next source operations

1. **E006 — source revision invalidation.** Start with `r2_ci_revision_apply_tx`, then follow the three `ci_source_revision` mutation triggers in both `r2_ci_history_epoch.h` and `r2_ci_inventory_state.h`. Read the consumers at `r2_ci_history_epoch_read_tx` and `r2_ci_inventory_boundary_tx`, and the prepared replay path through `r2_ci_prepared_apply.h`. History dependencies are classification evidence and its root. Inventory adds subject, object and comparison cue. One revision needs a bounded producer and an immediate stale-proof check while dependent work is pending. Check a candidate linked by more than one role, old/new keys, links removed before deferred work drains, observation-only writes, owner/generation changes, DELETE/WAL restart and old readers. A global change stamp for all current candidates or a full scan of unchanged candidate history on every read would break the existing locality or bounded-work contract.
2. **E001 — prepared projection currentness.** Start with `r2_ci_prepared_target_cursor_tx` in `r2_ci_prepared_cut.h`, followed by `r2_ci_prepared_current_tx`, delivery post-apply and open-state recovery. Compare the previous full proof to the needed incremental prefix proof and define how schema, canonical rows, committed receipt lineage and canonical mutation invalidate it across transactions and restart. Keep independent projection commit and episodic ACK. Keep complete exact verification where reopen or restore requires it. The two foreground snapshots straddle native I/O and must stay separate. Do not carry a reservation through native evidence or model calls.

## Verification boundary

Source was manually traced and checked with strict C syntax passes against the staged dependency snapshot for disabled, original, prepared and single-file configurations and affected native/scheduler fixtures. Python files received source syntax checks and the launcher received Bash syntax checking. Audit 8758 checked original and prepared scheduler, single-file binding and extended semantic fixture syntax. Audit 8759 checked prepared delivery, apply, scheduler and open fixture syntax. SQL migration and runtime behavior, lock release, replay, deadlines, model quality and native performance still require executable evidence. No executable fixture, live launch, inference, workflow or final acceptance ran. The controller's existing local checkout had unrelated uncommitted work on a different branch; these commits were built from and published to the exact GitHub Phase G tip.

Leave final executable acceptance to the creator. When the remaining source proofs are complete, use the original ordinary and leak-enabled workloads and existing retained archives. Reconcile G08-A3/A4/A5 and G11-A3/A6/A7 using the [acceptance ledger](PHASE_G_ACCEPTANCE_CLOSURE.md) and original [native sequence](PHASE_G_NATIVE_HANDOFF.md). Preserve the candidate-only real-model packet, the failed paired comparisons and the fixed historical V40 baseline. The frozen comparator's archived context misses and effective-control mismatches remain separate from candidate correctness; any change to that methodology needs creator/workbook agreement.
