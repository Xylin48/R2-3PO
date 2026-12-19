# R2-3PO Phase G handoff — regular ChatGPT to Work Mode

## Resume point

| Item | Current checkpoint |
|---|---|
| Repository | Xylin48/R2-3PO |
| Branch | `phase-g/migration-resource-evaluation-2026-12-13` |
| Latest documented audit | 8737 |
| Pre-handoff HEAD | `f350ff708f225e27a4b7bd96df033f5d3e9325b1` |
| Latest runtime source correction | `0efc58402638da617abeaccd0d69963558a9b951` |
| Frozen historical baseline | `d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc` |
| Fixed source inventory | 55/55 previously established |
| Formal acceptance | 9/11 (81.82%) |
| Prerequisites | 49 executed, 4 partial, 2 blocked |
| Deferred | G12 |

This is the fresh outgoing assignment. Regular ChatGPT writes `handoff.md`; Work Mode writes the separate return file `R2_PHASE_G_RETURN_HANDOFF.md`. The previous handoffs are preserved in Git history, not active instructions. Reconcile the actual branch HEAD before making edits. Read READ_FIRST.txt, the original five workbook volumes, [acceptance closure ledger](PHASE_G_ACCEPTANCE_CLOSURE.md), [implementation log](IMPLEMENTATION_LOG.txt), [source obligations](PHASE_G_SOURCE_OBLIGATIONS.md), and [native closure sequence](PHASE_G_NATIVE_HANDOFF.md). The historical Work Mode return at commit `e06295f321e697908f99ae63ad29c671b8497288` remains available in Git history. Do not restart already completed work.

## Completed during regular ChatGPT continuation

- Audits 8735–8736: independently reviewed the remaining 84 actual pinned candidate-model replies, bringing the review to 140/140, with all exact evidence identities reconciled. Task: 109 pass/31 fail; grounding: 96 pass/20 fail/24 uncertain; continuity: 25 pass/3 fail; attribution: 48 pass/18 fail/2 uncertain. These are candidate-only fixed-context diagnostics, not paired or interactive model acceptance.
- Recovered both successful three-file full-review cases from the original failed full-review matrix: 53 root assessments, 27 synthesis pages, adopted result, 53 native delivery sources, 36 exact foreground exchanges, contradiction and disputed follow-up, and clean shutdown. G08 has 16/21 individually qualifying cases per build, including 15/21 fully matched cases. Four-file full-review timed out; one-file full-review not reached. Both deferred-review modes stopped after second-pass synthesis without the subsequent decision request. Original failed verdicts remain unchanged.
- Source commit `0efc58402638da617abeaccd0d69963558a9b951`: removed a redundant same-transaction receipt-chain traversal in `r2_ci_prepared_open_state_checked` in `r2_ci_prepared_open.h`, exact blob `582bb9573850e8fe1a3a0cb2a628a31dea74dc0f`. Preserves original authenticated cursors, canonical row hashes, zero-cut seed, foreign keys, initial history, pending/replay and apply/ACK checks. No measured speedup yet.
- Audit 8737: permanently archived 25 original ZIPs (67,504,309 bytes) and complete scored review in [evidence/8737](evidence/8737/) at commit `5bea4be0cea285a86cdb8dd4d30ea16fbbbe710d`. Both preservation and local verification matched exact archive checksums and Git identities. [Scored packet](evidence/8737/review/R2-Phase-G-8737-reviewed-candidate.json) SHA-256 `288b0b6fa4a93927fc5accbe50d4a51462915fd49b6c8f85d5f770427a7b33d7`. Do not repeat completed model review or recover these archives again without a concrete discrepancy.
- Read the original SQLite profile in [profile-readback.json](evidence/8737/profile-readback.json). Four-file restart measured 526,110,681 derived VM steps vs. 23,168,762 for three-file. One-file also had high VM work. These observations support investigation of the actual expensive paths, not a proven sole cause or new benchmark verdict.

## First unfinished operation — reconcile newly terminal hosted results

The following states were verified immediately before this handoff. They supersede the earlier in-progress observations in Audit 8737, but the newly terminal archive contents have not yet been independently read back and the acceptance ledger has not been promoted.

| Original job | Terminal outcome | Artifact / SHA-256 |
|---|---|---|
| [Ordinary current-cut regression](https://github.com/Xylin48/R2-3PO/actions/runs/50498784426/job/155817247780) | Success; independently read back, 4/4 fixture jobs and strict prepared-host build | 17313908171 / `5c52dfaf2a84ead2ee30af0c865769ad62caab22f1aee2f384df79152a51fa68` |
| [Leak-enabled current-cut regression](https://github.com/Xylin48/R2-3PO/actions/runs/50498784426/job/155817247475) | Success; logs report 21/21 cut, 56/56 delivery, 50/50 open, 30/30 history, 8 scheduler cases and 6826 visits, strict host build | 17314761498 / `18991201d82efbb2a978484d98967cb91a8814a2fad84d22b110ff019b21af72` |
| [Corrected paired V40](https://github.com/Xylin48/R2-3PO/actions/runs/50486228168/job/155778758188) | Failed, exit 2. Exact failure report not yet inspected. Log includes a fixture HTTP broken pipe; do not assume it explains the verdict. | 17314196967 / `7bbdbbf82e626b839f88422dc734a16b0c2a59df0d8c2832fd8d10ac6026bd42` |

1. Download the three exact archives, verify hashes, source revisions, actual exit statuses, regression logs and binaries. Retain them durably using the existing evidence preservation mechanism on `phase-g/evidence-8720`, with only the verified evidence subtree transferred into the active Phase G branch. Preserve both failed paired V40 runs separately. The corrected paired run used candidate `957f9265eea609ed31e85db90c40c09966a9161e`, not the later current-cut correction. Inspect its actual workload-progress.json, per-case receipts, full original transport, projection cuts and live-drain outcome; reconcile against the original failed comparison. Identify concrete causes from the source and retained evidence, not the exit code or broken pipe alone. Record the next audit in the existing ledger and implementation log.
2. G08-A3/A4: both modes of the current-cut regression have succeeded at the latest source correction, subject to final archive readback. Use the original `tests/r2_cognitive_mixed_adoption_matrix.py` and existing isolated-host fixtures to complete the remaining original full/deferred cases in both modes. Retain the individual three-file successes and existing matched 15 cases per build; preserve the original full matched-layout verifier and deferral/restart/feedback contracts. Continue exact stopped-state diagnostics only where they address an established issue. Keep original 4096 history, 32 turns, 0.5-second writer interval and 900-second allowance. Do not replace complete matrix acceptance with a resumed diagnostic or change acceptance predicates merely to get a pass.
3. G08-A5/G11-A6: preserve the complete 140-response candidate diagnostic and its original failed source workload. Use existing `tests/r2_cognitive_model_quality.py` and `tests/r2_cognitive_model_replay.py` for the outstanding original comparative/interactive evidence, with pinned model digest `46e0c10c039e019119339687c3c1757cc81b9da49709a3b3924863ba87ca666e` and context 8192. Do not relabel diagnostic review completion as formal quality acceptance.
4. G11-A3/A7: investigate the new paired failure, then pursue the original pinned baseline/candidate 40 cold/warm trials through `tests/r2_cognitive_cross_revision_workload.py --cache-protocol paired` with the existing 180-second window, matched actual request and corpus controls, live delivery, restart and projection receipts; retain separate SQLite profiling. Complete the original comparative model review when its prerequisite workload qualifies. Preserve 36 original delivery-component trials and nine regeneration cases. No changes to frozen historical baseline, topology selection, or original workbook requirements.

## Scope and work method

Accepted gates G01, G02, G03, G04, G05, G06, G07, G09, G10 stay accepted unless concrete new evidence invalidates a specific requirement. G08-A3/A4/A5 and G11-A6 remain partial; G11-A3/A7 blocked. Source inventory 55/55, formal acceptance 9/11, prerequisite groups 49 executed/4 partial/2 blocked. G12 remains deferred. Keep all counts separate and award acceptance only for the original complete evidence contract.

Carry forward the disposable-host debugging authorization recorded by Work Mode in its previous return. Existing launch branch `phase-g/acceptance-8719`; existing evidence branch `phase-g/evidence-8720`. User retains final physical/executable acceptance authority. Use private disposable fixtures, never the physical installation or production databases. Do not merge to main, deploy, force-push, choose a production topology, or begin Alternate Self Lab, Living Colors or later phases. Preserve architecture, compatibility, exact source identities and existing evidence. Correct concrete root causes rather than adding speculative requirements or extending completed stages.

Work through multiple actionable requirements in sustained blocks. Send progress panels and checklists between substantial blocks, then continue working. Do not treat a checkpoint as the end of the assignment. If a native or hosted operation blocks, proceed with independent original obligations and document the exact dependency. Do not spend the session inventing redundant harnesses or tests.

## Required return handoff

Create a fresh `docs/cognitive-integration/R2_PHASE_G_RETURN_HANDOFF.md` on the active branch when returning work to regular ChatGPT. Its absence at the beginning of this session is intentional. Do not overwrite this outgoing handoff.

Record the actual branch, pre-handoff HEAD, source anchors, latest audit, original requirement IDs advanced, start/end source and acceptance counts, files/functions inspected or changed, exact defect causes, patches, verification results, preserved evidence identities and locations, outstanding blockers, and the first precise unfinished operation. Distinguish source fixes, component regressions, failed workload evidence and complete formal acceptance. Update the existing acceptance ledger and implementation log. Provide the user a corresponding continuation prompt linking to the fresh return file and instructing regular ChatGPT to reconcile the latest branch tip before continuing. Verify the remote branch after committing and report its actual resulting SHA. Regular ChatGPT will create the next outgoing `handoff.md` when required.
