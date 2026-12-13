# R2-3PO Work Mode return handoff

December 13, 2026 · P5, Phase G · Audit 769

Continue `Xylin48/R2-3PO` on `phase-g/migration-resource-evaluation-2026-12-13`.
Starting commit was `a3bdfddf548c6fb98c8b392e478aaecb4c5839cd` (Audit 760).
Latest implementation commit is `ab349eafc42972545dad8302cbc443b172e843ce` (Audit 769).
The incoming branch HEAD was `2e1119c7027484b35d2023812a708fc74bcc519c`,
which already contained the Audit 768 handoff. Its content matched the
saved copy. Resolve the current branch ref and advance from it. See [the current implementation log](IMPLEMENTATION_LOG_CACHE.txt),
[the Phase G catalog and resource record](PHASE_G_STORAGE_EVALUATION.md),
and [the five-volume workbook index](READ_FIRST.txt). The old Phase F return
handoff is preserved at the starting commit. Its historical V38/V39 rollback
results and V37 restart evidence also appear in Audits 665–674 of the log.

## Implementation checkpoints

| Audit and commit | Files and result |
| --- | --- |
| 761 · `512805e7af17003bdd9b1879af0eec7b32b1e86c` | `tests/r2_cognitive_single_file.py`, `tests/r2_cognitive_single_file_test.py`. Namespace two independent cumulative manifest catalogs, their immutable identity triggers, and the workspace/index audit epochs. Preserve the original separate tables, FK targets, trigger behavior and sequence state. |
| 762 · `431866d7476c4ad8b535e688b9489b37c22b680f` | `r2_ci_turn_scan.h`, `tests/r2_ci_single_file_feed_experiment.h`, `tests/cognitive_single_file_binding_runtime.c`. The exact gap read propagates SQL failure separately from absence or an already-repaired row, while the legacy checkpoint requires exact success and still handles the pre-repair-column schema. |
| 763 · `eb6204efe7081cdc3ca8ab8cdca4577a9a120b3f` | `tests/cognitive_single_file_prepare.c`, `tests/r2_cognitive_single_file_runtime.py`, `tests/run_cognitive_runtime.py`. The native runner supplies the binding probe with actual prepared roles, a sealed snapshot, external expected hashes and lineage, and fixture data in both manifest namespaces. Compare prepared and detached dependency sets. |
| 764 · `75cf2b478fe4ab04bca6d24e61092d72264b1269` | `tests/r2_cognitive_topology_inventory.py`. Retain the table-level SQLite READ that was dropped when JOIN USING omitted the right-side table's column and origin. Continue to report ambiguous program attribution explicitly. |
| 765 · `efa61dfdf0e1cc0b7550076dc3e36a8ea5847683` | `r2_ci_audit_epoch.h`, `r2_ci_concept_review.h`, `r2_ci_concept_sources.h`, `r2_ci_concept_thread.h`, `r2_ci_inventory_native_state.h`, `r2_ci_metacognition.h`. Observe saved concept work in one shared role-bound read transaction. Preserve legacy public contracts, review digests and thread terminal behavior. |
| 765 (continued) | `r2_ci_cumulative_manifest.h`, `r2_ci_cumulative_manifest_store.h`, `r2_ci_extended_transfer.h`, `r2_ci_knowledge_attention.h`, `r2_ci_knowledge_result.h`. Parameterize readback and adoption assessment so populated detached hypotheses and publication use the actual index manifest, stage and audit scope. |
| 765 (continued) | `tests/r2_ci_single_file_delivery_experiment.h`, `tests/r2_ci_single_file_recurrent_experiment.h`, `tests/r2_ci_single_file_scheduler_experiment.h`, `tests/cognitive_single_file_binding_runtime.c`. Add the tenth detached lane for nonterminal concept discovery and exercise a populated concept and hypothesis. |
| 766–767 · `17b85cd72d13d344063a1502bcd24464ee480ba6` | `tests/cognitive_single_file_binding_runtime.c`, `tests/r2_ci_single_file_recurrent_experiment.h`, `tests/r2_cognitive_single_file_runtime.py`, `tests/run_cognitive_runtime.py`. Actual owned-claim consolidation, failed ACK after commit, exact replay without native I/O, revised-input supersession, and sealed detached extended delivery of a real pending fixture. The sweep discards its disposable state mid-pass, then publishes one result and one proof before later acknowledging the exact receipt. |
| 769 · `ab349eafc42972545dad8302cbc443b172e843ce` | `r2_ci_concept_selection.h`, `r2_ci_concept_rotation_gap.h`, `r2_ci_concept_comparison_cursor.h`, `tests/cognitive_concept_continuation_runtime.c`. After the separate index review, explicit selection revalidates the saved workspace checkpoint and reads both traversal cursor families in one transaction. A stale selection returns retry before publishing a refresh plan. The cursor readers have transaction-owned forms and retain their original standalone wrappers. |

The observed full catalog, the four-file dependency probe and the isolated
binding measurement are recorded at Audit 768. Directly invoking
`r2_ci_runtime_prepare` prepares schemas but leaves the runtime-set witness
absent by design. `r2_ci_scheduler_open_native` is the actual preparation
entry point used by the new fixture. A TEMP trigger was unsuitable for
injecting the ACK failure because binding deliberately refuses temporary
schema objects. The final regression uses a single-operation SQLite
authorizer to deny the queue state update without altering the catalog.

## Audit 769 verification

All 413 tracked paths and modes in the implementation commit were matched
against the verified build inputs. A second workspace connection advances
the thread while the index review runs. The new regression fails against
the Audit 768 implementation. With the fix, selection returns retry with an
empty plan, the read transaction closes, and selecting the updated version
succeeds. Strict legacy and cognitive Makefile link modes passed. The focused
concept continuation, comparison rotation, and accumulating classification
history fixtures passed. The continuation fixture also passed ASan/UBSan
with leak detection disabled. The extended semantic fixture passed its explicit choice, restart,
changed-membership and revision-aware recall checks.
No live R2 process was launched.

## Reproduce Audit 768 checks

From the exact implementation tree, build both link modes in scratch:

```sh
mkdir -p /tmp/r2-phaseg-build
make TARGET=/tmp/r2-phaseg-build/final-r2
make COGNITIVE=1 TARGET=/tmp/r2-phaseg-build/final-r2-cognitive
python3 tests/r2_cognitive_single_file_test.py
python3 tests/r2_cognitive_topology_inventory_test.py
python3 tests/run_cognitive_runtime.py --timeout 360
```

Both Makefile link modes succeeded with GCC 15.2.0, SQLite 3.46.1, OpenSSL
3.5.5, PulseAudio 17.0, libcurl 8.18.0 and json-c 0.18. Python assembly 4/4
and topology 8/8 passed. The exact Audit 767 implementation tree passed 55/55 native fixtures, including the prepared binding probe and sealed manifest delivery after a simulated sweep restart.

The runner links native components with
`-std=c11 -Wall -Wextra -Werror -g -I. -lsqlite3 -lcrypto -ljson-c`.
The first baseline run was 53/55. Its default 120-second limit timed out the
long semantic fixture, and its old runner invoked the binding probe without
arguments. The explicit 360-second runner allowed the semantic fixture to
finish. Standalone linking initially omitted json-c. The repository runner
already included it, and the corrected manual link completed.

Focused checks used `-fsanitize=address,undefined -fno-sanitize-recover=all -no-pie`,
`ASAN_OPTIONS=detect_leaks=0:halt_on_error=1` and
`UBSAN_OPTIONS=halt_on_error=1`. Stage topology, expanded adoption,
knowledge attention, queue scan, prepared binding/claim and detached delivery
passed those checks. LeakSanitizer itself failed in this sandbox with its
thread-inspection/ptrace diagnostic. Leak testing remains open.

For manual reproduction of the actual extended delivery, build
`tests/cognitive_extended_semantic_runtime.c` and
`tests/cognitive_single_file_binding_runtime.c` with the flags above without
sanitizers. Then seed a fresh disposable directory with
`cognitive_extended_semantic_runtime --seed-compatibility /absolute/fixture 1`.
The seed writes its real workspace, queue, index and synthetic native source
through the established component path. Use
`tests/r2_cognitive_single_file_runtime.py` function `run_extended_delivery`
to run the seed, use the real snapshot wrapper, pass the assembler's report
to `--exercise-delivery FIXTURE_NATIVE_DB`, and exercise exact transfer/replay
on a private copy. No expected lineage is read from the candidate at probe time.
Do not supply an installed native store to this fixture.

For the catalog, use
`python3 tests/r2_cognitive_topology_report.py --snapshot SEALED`.
The prepared three-role catalog yielded 102 tables, 174 triggers, 133 FK
edges and 757 compiled accesses. There were zero unresolved accesses or
unobserved programs. The detached catalog added two metadata tables.
Generated columns, views and rowid cases use the synthetic assembly fixture.
The runnable native fixtures do not certify physical R2 or the five deployed
native databases.

The narrow binding experiment used 500 reads per round, five alternating
rounds, read-only prepared handles, and `clock_gettime(CLOCK_MONOTONIC)`.
Call `r2_ci_coordinator_binding_snapshot` on the original sealed role
connections and `r2_ci_single_file_binding_snapshot` on the assembled file
with the report's expected identity. Use `SQLITE_TRACE_STMT` on the separate
20-read warm-up only. The observed medians were 183.819 and 1293.037 µs,
respectively, with 17 and 19 traced statements. Keep this isolated check
separate from end-to-end contention and throughput evaluation.

Shell `git ls-remote https://github.com/Xylin48/R2-3PO.git refs/heads/phase-g/migration-resource-evaluation-2026-12-13`
still returns `Could not resolve host: github.com`. The GitHub connector
provided the exact branch ref, commit and recursive tree. Reconstructing
from ancestor `5dedcf16370f07d22316efa29c7eeab077ee4824` plus 91 pinned
changed paths verified all 411 starting blobs and modes against tree
`ba5eb64c3d470dfb39b6c9b9a5fa98022c1834e2`. The committed implementation
tree's 411 other tracked blobs also matched the working copy. A normal
networked clone remains unavailable in this shell; GitHub reads and
fast-forward updates succeeded. Daybreak returned
`security_cloud_access_denied` on the repository scan history request.

## Workbook gates

- [x] CI-22 prepared derived-role assembly and externally bound probe,
  including data, lineage, catalog dependencies and independent namespaces.
- [x] Detached repaired gap, owned claim, superseded revision, result before
  ACK, and exact replay in disposable fixtures.
- [x] Detached transfer, verification and reobservation of an already exported
  real fixture stage. A volatile sweep reset is exercised.
- [x] First binding-cost sample and explicit four-file dependency inventory.
- [x] Selection cursor snapshot and stale-version regression on the existing
  workspace/index path. The transaction-owned readers are ready for the bound path.
- [ ] Full single-file selection, refresh, native manifest export, reasoning,
  classification, ordinary knowledge writes, formation, history/inventory
  and foreground context parity.
- [ ] Four concurrent detached delivery flights with fairness, yield, stage
  mutations and process restart at the two commit boundaries.
- [ ] Equivalent four-file prototype, native ownership/enrollment and equivalent
  same-workload resource comparison. CI-22 remains open.
- [ ] Final exact-head V37 feedback and V40 sustained workload. The earlier Phase F
  120-record V40 run drained. The 4,096-record run exceeded its 180-second
  window. Prior V38/V39 eight-transition executable compatibility passed.
  Rerun first install, detached restore, upgrade and rollback on the eventual
  candidate for CI-21 and CI-23. Physical and real-model gates remain open.

## Continue in dependency order

1. Extend bound concept discovery to explicit selection. Reuse the
   transaction-owned rotation and comparison cursor reads added in Audit 769
   with the existing bound continuation, review and source inventory reads.
   Use the namespaced workspace audit epoch and index audit/identity epochs
   across root/gap/rank verification. Run native observations outside derived
   transactions, then revalidate the selected version and exact revisions.
   Exercise a populated selection on a disposable sealed candidate.
2. Adapt `r2_ci_extended_audit_begin/current`, the durable cursor and
   `r2_ci_extended_manifest_export_begin/next` before the detached stage
   builder. The Audit 767 seed starts with a real workspace stage made by
   the three-file implementation. The next fixture should create that stage
   on the shared connection from actual selection/audit inputs and then run
   the same verified delivery. Preserve separate stage epochs. Include
   interrupted writes, a real reopen, a source change, and all four flight
   slots with actual accepted receipts.
3. Follow reasoning/classification, ordinary knowledge intent and formation
   writes, then history/inventory and foreground context assembly. The
   role-local cumulative manifest store has bound readback. Its write path
   and explicit shared-file ownership still need adaptation. Verify no native
   callback while a derived transaction is held and distinguish malformed
   state from temporary source unavailability.
4. Use the measured index split in `PHASE_G_STORAGE_EVALUATION.md` as an
   inventory input. Establish explicit foreign-reference projection and
   invalidation contracts for the 15 FK and 79 trigger crossings before
   moving any table. Use local commit receipts, replay and independent
   acknowledgments across files. Verify application joins and durable
   reconciliation. Run the matched topology workload after semantic
   equivalence, then carry out the outstanding compatibility gates.

Engineering choices made during the workload were the additional fixed
role namespace mappings, a tenth experimental scheduler lane for discovery,
the acknowledgment failure injection in fixtures, the sample index partition
and the binding microbenchmark protocol. Production still defaults to its
existing three derived files. No live runtime, physical deployment, main
merge, startup prompt change, allocation redesign, Alternate Self Lab or
Living Colors integration was performed.
