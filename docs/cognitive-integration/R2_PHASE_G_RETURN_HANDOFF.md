# R2-3PO Phase G return handoff

December 20, 2026 · Manual source-only repair workload

Resume source repair from the current Phase G branch. Read the full [Permanent Development Information Book](R2_DEVELOPMENT_INFORMATION_BOOK.md) and [Phase G handoff](handoff.md), then reconcile the live [error ledger](../../error.txt) and the original workbook sections that govern the affected paths. The creator authorized repairs after the earlier audit handoff. Use manual execution tracing through the actual owners and their dependent paths. Final executable and physical-machine acceptance belongs to the creator.

## Verified branch state

| Item | Value |
| --- | --- |
| Repository | `Xylin48/R2-3PO` |
| Branch | `phase-g/migration-resource-evaluation-2026-12-13` |
| Incoming verified commit | `84c263ee2c2e876b0f0ee5681ca54874e826f9a3` |
| Last implementation commit | `b04a635a43bbf528ae73b689045b776b3316e5c7` |
| Initial outstanding ledger | 9 confirmed, 17 conditional |
| Current outstanding ledger | 7 confirmed, 7 conditional |
| Fully repaired and removed | 12 |
| New entries | 0 |
| Net reduction | 12 |
| Repair completion for the 26 entries open at entry | 12/26 (46.15%) |
| Highest historically assigned IDs observed in ledger history | E048 and C027 |

The next unused IDs are E049 and C028 if a fresh history check shows no newer assignments. The former return handoff in Git history records audit block 64. The current assignment is repair. The 46.15% figure covers this workload's opening ledger only. Existing workbook implementation and historical acceptance evidence retain their original scope. No build, fixture, installer, native audit, model inference or acceptance execution ran in this workload.

## Completed repairs

| Commit | Entries | Correction and manual source verification |
| --- | --- | --- |
| `62628db578c4f343dd7ffdc57a34c3afd3135710` | C013, C023, C025 | Validate full-width SQLite seal and assessment values before interpretation, invalidate both affected cache scopes, and surface a rollback that leaves a transaction open as an error. Traced legacy and sealed deferrals, coverage, synthesis and stale checkpoints. |
| `20fae4a8d1e73c53d0f8fe3bdd5b7c057552c26f` | E036, C024 | Reconcile application boundary source pins and bounded replay symbol. Require matching application and runtime catalogs after retaining the seed report and before measuring layouts. |
| `ff4caa13e4c4e771b04b4303dadd36dccf6f836e` | C022 | Add the Life Log start-event index and use separate start/end existence predicates. Trace duplicate references and NULL end through the committed native evidence snapshot. |
| `539bdd090fa7247d41244f1bb04f9441b9042c51` | C026 | Reopen the closed single-file candidate and compare same-owner trigger order against the sealed original roles under explicit renames. Reuse ordered lookup for split verification. |
| `7ce38856e489cfb41e14dcef93e6939bd6e41a5d` | C017 | List both accessible food sources at home and keep the existence check's short circuit. Trace the exact source-specific action to authoritative stock. |
| `7c8edcfa7adfe4af2a1430cd6db4df42562a0d61` | C018 | Settle retained inventory and purchase transactions under the existing owner locks before a later independent stock change. The old purchase's stock witness remains available until settlement. |
| `7bc59525a5fbdf78eacd74914f401babead2b24e` | C019 | Pin each native relationship traversal's database views before the first relationship. Report their per-database scope; stop writers for a coherent set. Trace failure and reader cleanup. |
| `e6316357ad7e8858afb960a47de75b6bcf3fde77` | C020 | Rebuild the retained adoption, assessment, synthesis and retry evidence from stopped semantic rows and original HTTP offers, using the existing live verifier and the common seed's identities. |
| `d931ff0bf5386cea6f45db60cc7670b15701bc0b` | E039 | Pin the wrapper and deployment guide to the verified immutable candidate bootstrap bytes. The old pin remains in the implementation log. The original protection and release-signoff checks remain in force. E030 is open. |

See [IMPLEMENTATION_LOG.txt](IMPLEMENTATION_LOG.txt) for dependent files and fixture source added to cover the changes. Each repair or partial repair was committed with its ledger change and the exact changed source was read back. The branch compare showed 11 implementation commits ahead of the incoming verified revision. The information book and outgoing handoff stayed intact. The full historical ledger was retrieved. All active entry records were reviewed and the retired high IDs were checked in commit history. Some archived inventory lines were consulted through their headings and metadata.

## Partial repairs and continuation

- **E020** at `b04a635a43bbf528ae73b689045b776b3316e5c7`. An incidental translated observation can be dropped whole in packing before the first Llama dispatch, preserving the text allocation and prompt attribution. Explicitly requested observations and missing-source notices remain open. Trace the current main allocator, the required preceding exchange, and the joined system/template cost as one allocation. Preserve exact visual evidence, exact user text and the text/vision model split. A required-source path must establish behavior when the complete observation cannot fit.
- **E040** at `e64b1beaedc0e5535e8cdedf6aac1f6e2acc727d`. The shared formation serializer now preserves both exact bounded utterances at their maximum JSON escape size. The original, prepared and single-file callers still reprepare unchanged input after a deterministic configured-context miss. Trace the configuration lifetime, source revisions, pending traversal and durable disposition before changing retry. Keep temporary allocator/transport errors and a changed context or source basis retryable.

**Outstanding confirmed entries:** E001, E020, E027, E030, E034, E040, E041.

**Outstanding conditional entries:** C010, C011, C012, C014, C015, C016, C021.

**Deleted entries:** E036, E039, C013, C017, C018, C019, C020, C022, C023, C024, C025, C026.

## Next source operation

1. Verify the live tip and reconcile changes since the last implementation commit. Continue from the active ledger.
2. Trace the remaining Reality journals as one dependency group. Start E027 at `reality_move_item_to_fridge`, `r2_fridge_take` and `r2_reality_fridge_eat_with_experience`, through transfer commit/recovery and each bridge publication. The C018 gate settles old intent before stock mutation. It leaves event publication and rollback ordering in E027 open. For E034, follow `maybe_record_starvation`, startup catch-up, the meal reset, and both factual destinations. Its flag currently means claimed, while the evidence write can still fail afterward. Preserve one threshold per meal interval and never retract an earlier valid interval when a new meal resets the flag.
3. Trace E041 from turn acceptance and the pending conversation replay to the separate audio/visual availability association. Preserve selected ASR provenance separately from sampled availability. Continue E020 and E040 from the narrowed entries. For E030, preserve prior unit content, runtime versus persistent links and preexisting service activity through each rollback edge; any bootstrap source change requires the exact immutable pin reconciliation.
4. Keep E001's full-cut consistency proof intact while addressing history-dependent work. Establish the supported scenario for each remaining conditional before changing architecture or policy. Do not restart the completed audit. Continue in substantial blocks, updating the live ledger and implementation history together.

This handoff is a documentation-only successor to the last implementation commit listed above.
