# R2-3PO Phase G return handoff

Audit 8745 · 19 December 2026

| Checkpoint | Verified state |
| --- | --- |
| Repository | `Xylin48/R2-3PO` |
| Active branch | `phase-g/migration-resource-evaluation-2026-12-13` |
| Incoming evidence anchor | `83977765d5827b88c370eea053e129c0ffc606e7` (Audit 8743) |
| Latest executable-source commit | `c0b4578364ae60ccd98a5adc648f55e01fe32f55` |
| Fixed source implementation | 55/55 |
| Formal acceptance | 9/11 (81.82%) |
| Fixed prerequisites | 49 executed, 5 partial, 1 blocked |
| Accepted | G01, G02, G03, G04, G05, G06, G07, G09, G10 |
| Open | **G08 and G11** |
| Deferred | G12, which requires separate creator authorization |

The current branch tip may contain later evidence or documentation. Reconcile it before making changes. The [acceptance ledger](PHASE_G_ACCEPTANCE_CLOSURE.md#audit-8745--stream-the-prepared-projection-receipt-prefix), [source obligations](PHASE_G_SOURCE_OBLIGATIONS.md) and five original workbook volumes under [READ_FIRST](READ_FIRST.txt) determine closure.

## Resume with the original G08 archive readback

1. Open [run 50502675085](https://github.com/Xylin48/R2-3PO/actions/runs/50502675085) at source `be44115cff5c385d723983306eff2aa3eea90d2e`. The ordinary and leak-enabled full-review jobs exited 1 at the 900-second terminal adoption wait while the host was still running. Preserve their original ZIPs [17315799925](https://github.com/Xylin48/R2-3PO/actions/runs/50502675085/artifacts/17315799925) and [17316673546](https://github.com/Xylin48/R2-3PO/actions/runs/50502675085/artifacts/17316673546). The ordinary deferred-review job also exited 1, this time in the wait for the first durable deferral before restart. Its [artifact 17317320036](https://github.com/Xylin48/R2-3PO/actions/runs/50502675085/artifacts/17317320036) is available. The leak-enabled deferred-review job also exited 1 at the first durable-deferral wait, with [artifact 17317081170](https://github.com/Xylin48/R2-3PO/actions/runs/50502675085/artifacts/17317081170). All four jobs have ended. Local DNS prevented byte-level readback of the full-review ZIPs in this pass.
2. For each ZIP, hash the archive, establish the revision and build mode, and read `matrix.jsonl` to locate each completed or failed layout. Join each completed `result.json` to its binary, model transcript, stopped native owners, decision and ACK state, and four-file projection cut where applicable. On failed layouts, read the last durable assessment, synthesis, decision, transfer and ACK state. This determines whether the outstanding cause is review pacing, projection cost, or a later handoff. The full-review logs end in `mixed_run`'s terminal adoption wait, and the deferred-review logs end at its pre-restart `cut_ready` wait. Carry forward individually verified cases and preserve the failed matrix status. The previous evidence remains 16/21 individually qualifying and 15/21 fully matched per build.
3. Continue **G08-A3/A4** with only the missing original full/deferred scenario, layout and build-mode evidence once those artifacts are reconciled. The matrix on Audit 8744 now retains later independent cases when one layout fails and the common seed still verifies. It still requires all layouts for a matched verdict. Keep the original 4,096 history, 32 turns, 0.5-second interval and 900-second wait. Require 53 observed root assessments, 27 synthesis pages, durable deferral/restart where applicable, exact adoption and attribution, contradictory foreground experience, and clean completion under ordinary and leak-enabled ASan/UBSan.

## Complete the remaining comparison and real-model evidence

| Requirement | Existing evidence to reuse | Original evidence still due |
| --- | --- | --- |
| G08-A3/A4 | Five matched scenarios per build, original full-review three-file cases, and the scoped deferred stopped continuation at Audit 8739 | Full/deferred matched original-host verdicts across all three layouts and both builds, with the stopped native and transport witnesses above |
| G08-A5 and G11-A6 | 140/140 independently reviewed candidate-only pinned-model replies, with original failures and uncertainty preserved | Pinned model replay and independent grounding, relevance, attribution and continuity review of qualifying matched historical/current inputs |
| G11-A3 | Two original 40-case paired workloads, 36 delivery trials, nine regeneration trials and separate SQLite profile observations | Qualifying 40-case paired workload on the pinned baseline and current candidate at the fixed V40 plan |
| G11-A7 | Scope-bound timing, backlog, cache, SQLite profile and failure readbacks | Reconcile the qualifying workload and replay with foreground parity, fairness, backlog age and drain, projection convergence, resource use, rebuild and recovery costs, variance, and shutdown |

The frozen baseline is `d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc`. In the corrected prior paired run, all 28 candidate cases passed context coverage and all 12 baseline cases missed it. All 32 enabled cases missed live drain at the original 180-second endpoint. Actual request controls differed in 38/40 trials, including effective `num_predict` differences at the same requested context. The original replay rejected the comparison before inference. Keep both original reports and their transcripts. In `r2.c`, trace retrieval sizing and final request packing through `r2_fit_complete_input` before changing any control behavior. Both revisions can fit down the output allowance according to the assembled input. Reproduce any proposed comparison fix against the original request and context evidence. Preserve the baseline and the matched-control predicate.

For split-layout throughput, keep the separately instrumented Audit 8742/8743 profile data distinct from the paired V40 timing data. In the successor profile, four-file acknowledged 55/4,096 historical, 47/128 appended, and 11/35 foreground records and stopped one group behind projection head. One-file acknowledged 493/4,096 historical. Use the original readbacks to target the actual prepared projection and recurrent work. The counters alone cannot identify the expensive statements or establish a causal speedup.

Use the existing runners and command blocks in [PHASE_G_NATIVE_HANDOFF.md](PHASE_G_NATIVE_HANDOFF.md#current-phase-g-closure-sequence). The paired V40 job uses the same 4,096-history, 32-turn, batch-four, 8,192-context and 180-second settings, with repeat two, paired cache and observers, restart foreground, and concurrent writes. Run SQLite profiling separately. Use the real-model replay and independent review only after the comparison input checks pass. Leave final acceptance to the creator.

## Files changed and verification

- [`c0b45783`](https://github.com/Xylin48/R2-3PO/commit/c0b4578364ae60ccd98a5adc648f55e01fe32f55) changes `r2_ci_prepared_cut.h::r2_ci_prepared_target_cursor_tx`. Projection validation walks the source's applied prefix once in order beside the target receipts, with the same per-receipt and cursor comparisons and explicit prefix exhaustion. The original cut, delivery and open fixture sources and all 14 unchanged dependencies were hash-matched. Strict ordinary and sanitizer syntax checks passed. Their executable regressions and a measured four-file run remain due.

- [`292e29e4`](https://github.com/Xylin48/R2-3PO/commit/292e29e4baa050d7ddaeb57aec37c8fd11532f2c) updates `tests/r2_cognitive_mixed_adoption_matrix.py::execute`, `run_trial` and `verify_semantic_matrix_transcripts`. It retains independent outcomes while preserving a nonzero final verdict for incomplete matrices and checks the exact retained binary.
- [`49e58dd8`](https://github.com/Xylin48/R2-3PO/commit/49e58dd86b0af686cf0265c196f62173fbb972d7) and [`a67f6785`](https://github.com/Xylin48/R2-3PO/commit/a67f6785620ab414ac744d9dd6e4f06698df746f) update `tests/r2_cognitive_model_observation.py::verify_model_transcript` and the archived child and parent paths in `tests/r2_cognitive_cross_revision_workload.py`. They independently verify effective foreground controls, context, order, phase and observed response from the retained transport. They do not resolve the prior timing or parity shortfalls.
- Exact base blobs were checked, syntax compilation succeeded for the three changed Python files, and whitespace checks were clean. Runner behavior remains pending executable verification. This pass launched no R2 process, native acceptance runner, inference or hosted job. The checked-out local working tree was on a different, dirty branch and lacked the exact Phase G commit, so the changes were published directly on the existing Phase G branch.

After substantial progress, update the existing acceptance ledger with exact audit and source revision, requirement IDs, evidence reused, open items, and the next concrete operation. Continue with the other open gate if a workload or artifact is pending. Preserve the archived failures and all qualifying evidence. Keep production deployment, topology selection and G12 for separate creator authorization.
