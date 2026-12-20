# R2-3PO — Phase G Development Handoff

**Date:** December 20, 2026  
**Repository:** Xylin48/R2-3PO  
**Branch:** `phase-g/migration-resource-evaluation-2026-12-13`  
**Stage:** Post-audit manual source repairs  
**Last verified implementation revision:** `4db33f0c0bb6a00aed7bac20b87f7063738b896a`

## Read first — permanent versus rotating records

Read [R2_DEVELOPMENT_INFORMATION_BOOK.md](R2_DEVELOPMENT_INFORMATION_BOOK.md) completely. It is the permanent development guide, not a rotating handoff. Preserve it in place, byte-for-byte unless the creator explicitly requests a permanent methodology update. Do not delete it, clear it, replace it, or substitute this shorter document for it.

This file replaces the consumed outgoing handoff. The previous return handoff has been cleared because its work state is superseded here; the previous content remains in Git history. For this continuation, read the complete permanent information book, this handoff, the root [error.txt](../../error.txt), [IMPLEMENTATION_LOG.txt](IMPLEMENTATION_LOG.txt) as applicable, and the original workbook sections governing each repair. Verify the live branch HEAD and reconcile any subsequent work before editing. A handoff-only successor to the implementation revision above does not change the source baseline.

## 1. Scope and working method

The all-file audit is complete: the pinned audit inventory reported 651/651 files (225 production/configuration and 426 test/fixture files), 196,818 physical lines and 10,248,477 bytes. The historical source implementation milestone was 55/55. Do not restart the audit or treat old formal acceptance gates as missing source features. The historical formal acceptance result was 4/11; final executable and physical-machine acceptance belongs to the creator. No new execution or acceptance occurred in the current repair workload.

Work from the live ledger and actual code. Mentally execute the source as R2, from the original trigger to each dependent behavior, write, read, acknowledgement, failure, restart and subsequent experience. Trace the full interaction, not merely the immediate erroneous line. Preserve original workbook functionality, existing data, compatibility, source identities, native ownership, model separation, and established repairs. Where an upstream correction requires a downstream change, make and retrace both. Do not disguise defects by introducing generic fallback replies, reducing workload, inventing new criteria, or replacing intended behavior.

Keep this pass source-only: no builds, fixture execution, model inference, live database modifications, installation, systemd operations, privileged changes, physical host actions, deployment, merge to main, or topology selection. Updating source fixtures is permitted to express the original intended behavior, but do not claim they passed. Do not use PRs, CLs, CI, audit coverage or historical acceptance as proof of current correctness.

Read the whole outstanding ledger before development. Preserve the existing formatting, unresolved entries and historical identifiers. Remove a complete entry only after its cause and dependencies have been corrected and manually retraced; update partial entries in place. New findings must receive the next unused identifiers and the established fields (classification, location, trigger, root cause, actual/intended behavior, affected dependencies, consequences, evidence, uncertainty). Record completed repair history in the implementation log and Git commits, not as new active errors. The ledger contains older audit/repair narratives as well as outstanding entries: do not count repeated headings, supplementary notes, or historical dispositions as active defects.

Work through substantial continuous blocks. Commit related source, source-fixture and ledger changes together. Verify the resulting branch and changed file identities. Report real counts (confirmed and conditional, removed/added, net reduction and an explicit percentage denominator), then continue independent work rather than treating a commit/report as the end. At a genuine handoff, preserve the exact next operation, any draft artifacts and blockers, and the last implementation revision separately from documentation-only commits. Keep the permanent guide unchanged.

## 2. Verified current checkpoint

| Item | Value |
| --- | --- |
| Incoming implementation baseline | `b0d645867e5aa2711c31667f0b67db0e96040d7d` |
| Latest implementation commit | `4db33f0c0bb6a00aed7bac20b87f7063738b896a` |
| Incoming ledger | 7 confirmed + 5 conditional = 12 |
| Removed in current workload | E049, E034, E041 (3 confirmed) |
| Added in current workload | E050 (1 confirmed) |
| Current ledger | 5 confirmed + 5 conditional = 10 |
| Net reduction | 2 |
| Closure of entries originally open at baseline | 3/12 = 25.00% |
| Net reduction against baseline | 2/12 = 16.67% |
| Highest assigned IDs | E050, C027 |
| Next unused IDs, subject to live reconciliation | E051, C028 |
| New executable/physical acceptance | None |

The earlier return handoff counted 15 of 26 originally open entries removed over its two workloads, with one new confirmed finding. Including the current three removals and one new confirmed finding, that longer series accounts for 18 removals and two additions, leaving ten entries. Keep denominators explicit rather than confusing this accounting with the source implementation or audit milestone.

**Confirmed outstanding:** E001, E020 (partial), E030, E040 (partial), E050.  
**Conditional outstanding:** C010, C011, C012, C014, C021.

## 3. Completed source repairs in this workload

### E049 and E034 — committed factual delivery

Implementation commit: [23b82ff6e8d56e079a92a7c18f4b1eea04f7ee5c](https://github.com/Xylin48/R2-3PO/commit/23b82ff6e8d56e079a92a7c18f4b1eea04f7ee5c).

The authoritative Reality transaction now stages the exact factual occurrence before committing stock/needs/collection changes and its transfer phase. Both original factual records of each fridge take, store and meal are retained. Starvation claim and both threshold facts are staged with the clock advance at startup and during ordinary ticks. A later qualifying meal resets the current flag without discarding the earlier occurrence.

Reality's factual outbox holds separate acknowledgements for the text mirror and Life Log. The text writer reserves the inode and exact offset, checks the existing prefix, appends only missing bytes, syncs, verifies the named file, and acknowledges. A changed/conflicting file stays pending rather than guessing. Life Log retains a stable delivery key, exact source occurrence and original clock/session, and retries the memory pointer before acknowledging. The source record is retired only after both destinations acknowledge. Older journals or claims that never retained an exact occurrence cannot be retroactively reconstructed from conjecture.

The E027 atomic transfer correction remains essential: tracked state, collection memory and verified journal phase are committed together; pending rollback and committed factual publication are different operations. Do not reintroduce a stock mutation during factual replay.

Changed: Reality.c, Log.c, Log.h, tests/reality_needs_smoke.c, tests/life_log_legacy_schema_smoke.c, tests/r2_cognitive_boundary_catalog.py, error.txt, IMPLEMENTATION_LOG.txt. Existing source fixtures were extended for rejected delivery, partial append, committed meal restart and exact memory-pointer retry; no tests were run.

### E041 — durable sampled turn-source provenance

Implementation commit: [4db33f0c0bb6a00aed7bac20b87f7063738b896a](https://github.com/Xylin48/R2-3PO/commit/4db33f0c0bb6a00aed7bac20b87f7063738b896a).

r2.c now passes the exact captured source identities through r2_log_sampled_turn into r2_log_conversation_turn_sampled. Log.c stages the typed ordered list with the accepted conversation, its applicable learning/self-report intents and existing selected-evidence links. Independently for each pending source, log_publish_one_turn_source_locked publishes the exact child event, relationship and pending-row deletion in one checked transaction. It uses the accepted turn's original time/session. Failed child publication or ACK rolls back only that association and retains its source. The existing conversation replay lane includes these rows at startup and in bounded periodic work. Journal indexing remains outside the Life Log owner lock with existing startup reconciliation. Keep source availability distinct from attended media, interpretation, and selected speech/ASR evidence.

Changed: r2.c, Log.c, Log.h, tests/audio_provenance_persistence_runtime.c, tests/r2_cognitive_boundary_catalog.py, error.txt, IMPLEMENTATION_LOG.txt. Updated fixture source for changed/disappeared inputs, failed staging, ignored link, ignored pending-row deletion, independent archive/evidence links and restart. No executable verification was performed. Live branch and file identities were verified after publication.

### New finding E050 — distinct from factual history

The original meal transaction commits its food experience, then calls Addiction and Reward separately without retaining an original-experience delivery identity or checking their results. Reward's existing reconnect path only discovers already-created reward rows. The food-choice receiver creates a choice on every ordinary invocation. Factual replay alone does not restore these independent learning consequences. E050 is a new confirmed outstanding entry; it is not repaired.

## 4. Exact next source operation — finish E030 draft, then E050

E050 was initially traced after E041. The receiver-side chronology is not trivial: a delayed old food choice must not overwrite a newer enjoyment rating, and reward modifiers must decay from the original occurrence, not the retry time. E050 is still open and has no source edit on the active branch. While that design remained incomplete, work moved to the independently actionable E030 installer rollback.

**Resume E030 first from the preserved UNPUBLISHED draft snapshot:**

- Draft Git commit (not the active branch and not accepted): [0caa709c04c420338013408d7839b50877820eb6](https://github.com/Xylin48/R2-3PO/commit/0caa709c04c420338013408d7839b50877820eb6).
- Draft parent: `4db33f0c0bb6a00aed7bac20b87f7063738b896a`.
- Draft tools/r2_install_root_bootstrap.sh blob: `6a169c9a1beba9cbf3a69db3b51178be58b3a5d1`.
- Draft tests/r2_overnight_service_smoke.py blob: `5316a2fb9763bd7704ab3c1cb9055358f4e7c1cf`.
- Draft tests/test_overnight_permission_checks.sh blob: `46c52a2aacb6aa1163b53676da949325e95e6d12`.

Fetch those exact draft objects and compare them with current live source. Do not reset the active branch to the draft. The draft exists so the completed editing effort does not disappear with the conversation. It is neither a finished repair nor a verified test run. E030 remains in error.txt and there is no E030 implementation commit on the active branch.

The draft replaces the old Boolean enablement restoration with exact configuration capture: original unit entries and the installer-owned WantedBy links, including symlink identity, presence/absence receipts and original enablement classifications. Candidate unit replacement uses an atomic directory-entry rename rather than following a link target. Model-server start is separate from persistent boot-link creation; both persistent links are published only after core readiness. Cleanup attempts to stop the candidate before restoring the old executable and configuration, then restores the original private server activity. Existing runtime links, aliases, unrelated links and external linked-unit contents are intended to remain untouched. The embedded trusted unit bodies and privilege boundary remain unchanged. Draft fixtures cover early failure, runtime-only prior state, a conflicting persistent link, and first-install rollback.

**Remaining E030 retrace before publication:** compare all original and draft cleanup paths, including failed capture/stop, masked/linked/generated/transient/custom units, dangling or conflicting links, parent-directory ownership and symlink policy, failure between replacements or boot-link publications, interruption immediately after the executable rename, first install, failed rollback, exact original unit bytes/link/metadata and persistent versus runtime enablement, active/inactive state verification and final readiness. Check the fixture harness against the new state variables and actual command sequence; no fixture has run. Ensure restoration does not mutate original external unit targets or unrelated links and does not report success for an unknown service state or lost backup. Reconcile the installation guide and nonprivileged wrapper pin with the final reviewed bootstrap candidate. The currently published trusted bootstrap pin remains unchanged; do not silently authorize privileged installation. If an immutable source commit is needed before the documentation pin can name it, use an explicit source checkpoint followed by the pin/ledger reconciliation, not a circular self-reference. Read back and manually retrace the resulting source; remove E030 only after the entire repair is established.

Then resume E050: trace Reality.c:reality_eat_internal, food_preference_enjoyment_score and r2_reality_rate_food_experience; Reward.c:reward_apply_internal, r2_reward_reconnect_history and existing downstream receipt behavior; Addiction.c:record_choice, upsert_target_locked, update_status_locked and r2_addiction_record_food_choice. Capture the actual food experience identity, original occurrence time and applicable enjoyment evidence in the source transaction. Preserve qualifying meal semantics, E027, E049 and E034. Make independent owner delivery idempotent by source identity; do not use target/source/reason-only deduplication that collapses distinct meals. Check ordering of historical choice, newer rating, current projection and reward decay, failures before/after each owner commit, source ACK failures, retry after restart and unchanged legacy history. Preserve existing policy and downstream reconciliation. Do not invent missing old choices/rewards from historical data.

## 5. Remaining independently actionable work

- **E020 (partial):** Ordinary unsolicited oversized visual observations can already be omitted whole without suppressing the exact foreground text. Required explicit visual observations and no-source notices still need admission alongside mandatory units and whole historical exchanges. Trace the allocator, translated observation/notice insertion, final serialization and generation allowance. Preserve exact text and Llama/Qwen split; no reply regeneration or truncation.
- **E040 (partial):** The complete escaped formation payload is already carried. All three host callbacks (r2.c, tests/r2_ci_single_host_experiment.h, tests/r2_ci_prepared_host_experiment.h) still repeatedly prepare unchanged offers that cannot fit the current context. Preserve transient retry and reconsideration on relevant source or configuration changes; distinguish context admission from transport failures and model attempts.
- **E001 (partial history):** Complete bounded-work repair of recurring full-history projection authentication. Reuse the existing connection-owned cut proof and its exact validity/ownership boundaries; read every remaining active/supplementary entry and prior partial checkpoint. Do not weaken schema, canonical row, receipt-chain or acknowledgement consistency to improve the metric.
- **C010:** Camera geometry contract discrepancy; determine whether fixed 640x480 live acquisition is intended legacy policy or contradicts actual original requirements. Preserve deliberate recording geometry.
- **C011:** Observer database-identity deduplication; establish supported database replacement/restore behavior rather than inventing a new live-rotation requirement.
- **C012:** Prepared cue reconciliation may wait on a missing historical canonical ref. Current well-formed legacy publication creates endpoints; establish actual bound host/migration guarantees and supported unavailable/oversized behavior before classifying.
- **C014:** Game Boy case-colliding Linux cartridge filenames versus NOCASE inventory identity. Establish intended policy; preserve actual historical identity.
- **C021:** SQLite-owned working-set and lock duration at bounded evidence reads. Distinguish adapter-copy caps from complete operation cost; retain complete original native payload and oversize semantics.

Continue in dependency order; work on independently actionable entries even if one requires a policy decision or later runtime evidence. Do not count a conditional as resolved merely because it is conditional. The complete live ledger remains authoritative.

## 6. Records, previous work, and handoff discipline

The earlier source repairs, including C015, E027 and C016, remain documented in the consumed [return handoff at the incoming revision](https://github.com/Xylin48/R2-3PO/blob/b0d645867e5aa2711c31667f0b67db0e96040d7d/docs/cognitive-integration/R2_PHASE_G_RETURN_HANDOFF.md) and existing implementation history. The older [outgoing handoff at the last implementation revision](https://github.com/Xylin48/R2-3PO/blob/4db33f0c0bb6a00aed7bac20b87f7063738b896a/docs/cognitive-integration/handoff.md) retains the historical recovery account; do not reapply its obsolete next-work instructions. Read the original five workbook volumes and READ_FIRST.txt as needed; do not replace the original authority with any summary. Preserve the permanent information book blob `26bf4de198326f798e39031d491e1e9ea0bde857`.

Current limitations: all source closure in this workload is manual, not execution evidence. E030 has a saved draft only. E050 has an established source loss window and preliminary receiver-side chronology analysis only. E020/E040 remain partial; E001 and all five conditionals remain open. The user directed this handoff before additional repair work was completed. No source, ledger or guide-book changes are made by the handoff-only commit itself.

**Next action:** Verify the live HEAD, read the permanent guide and current ledger, fetch the preserved E030 draft against its parent, finish its complete source retrace and necessary corrections, then continue through the outstanding work. Do not stop at the first commit or progress panel.
