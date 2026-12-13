# Work Mode return handoff — Phase G, Audit 822

Repository: `Xylin48/R2-3PO`
Branch: `phase-g/migration-resource-evaluation-2026-12-13`
Starting HEAD: `8ae598eff25b04b61ff204e6e6f3be3b695dcc9c`
Last source/fixture commit: `6e27afe661cec5c38569213c6fc357c8b54528ad`
Implementation-log commit: `4fbb755e87d7d80d01f496cb6e21fbf77873c532`
Next audit: **823**.

This file is committed after the log commit. Resolve and verify the actual branch HEAD before beginning; do not reset to any SHA in this document. The previous return handoff (Audit 769) remains available at the starting HEAD and contains the exact historical build/fixture procedures. Current work is source-only, not integrated acceptance.

## Completed source changes and new unexecuted regression definitions

| Audit | Commit | Path and change |
|---|---|---|
| 819 | `ee9f4579934d70d1949bf29b38091a40e5b89691` | `tests/r2_ci_single_file_scheduler_experiment.h`: raw formation visit ownership separated from payload decoding. Malformed offers report error, remain pending and no longer pin the disposable finite-round cursor. Yield does not consume an unprocessed visit. |
| 820 | `a382ed8b3dcdc2bddbbfae3ee6416555ff58fc5d` | `r2_ci_inventory_native.h`: after seed/read/validation progress writes, verify the transaction-local observed epoch, membership, identity, and frozen catalog. Check exact visited item and persisted source observation again, including the current registry predicate for validation. Roll back derived progress if the boundary changes. |
| 821 | `b4185be29526fee3cd02d4bf981b72265156b526` | `tests/cognitive_extended_inventory_runtime.c`: regression definitions inject epoch/barrier mutations through seed/read/validation writes and require rollback. |
| 822 | `6e27afe661cec5c38569213c6fc357c8b54528ad` | `tests/cognitive_single_file_binding_runtime.c`: private prepared-role fixture defines a malformed fractional formation prior ID, error without native I/O, yield and reachability of the next valid offer. |

Four source/fixture commits: 101 additions, 12 deletions, four modified paths, zero removed paths; GitHub comparison was four ahead, zero behind. The cache log contains the detailed record. Nine original inventory SQL string fragments were counted and retained; this is not a behavior test.

## Verification and limitations

- GitHub branch and exact starting SHA verified; updated files and commits retrieved through connector. No main changes.
- READ_FIRST, all five workbook volumes, main/registry/Phase E implementation logs read. The cache log was retrieved in full, but only the relevant historical sections and recent workloads were reviewed line by line. Complete historical cache review remains outstanding. Phase G evaluation and old return handoff consulted.
- Local DNS lookup (`getent hosts github.com`) returned no address. `pkg-config --modversion libpulse` reported missing libpulse.pc. No checkout at the inspected /mnt/data or /tmp/r2* paths. No build or fixture execution performed. These are environmental observations, not failed code tests.
- Audit 769 Work Mode evidence is historical only. Do not report the previous 55/55 result or strict build passes as applying to the current head. Audits 770–822 require exact-head verification.
- No runtime, physical R2, production migration, deployment, main merge, or deferred subsystem work.

## Engineering decisions and remaining risks

The formation raw identity advances only when the owned lookup transaction closes successfully and there is no yield. Invalid offers are neither silently deleted nor acknowledged; their error remains visible. Test finite-round wrap, retained malformed state and restart, as well as the next valid offer.

Inventory fencing applies to the common helper including legacy callers. Capture the observed boundary AFTER a native callback has returned, before derived writes; compare that boundary after writes instead of requiring the frozen catalog's epoch to equal the live observed epoch. Preserve a native read traversal across content revisions and restart validation when its observed epoch changes. Derived rollback cannot undo a separately committed native registry observation; this is deliberate. Verify trigger effects and legacy compatibility, and measure overhead. Tests have not yet verified these choices. No topology selection.

## Workbook gates

- [x] Historical Audit 769 prepared-role assembly, binding and representative transfer/claim fixtures (historical evidence).
- [x] Initial binding-cost sample and four-file dependency inventory (historical evidence).
- [x] Detached explicit selection/reasoning/knowledge/formation/history/inventory source adapters and 15-lane experimental scheduler, implemented through Audit 818; verification incomplete.
- [x] Audit 819–822 source corrections and regression definitions committed.
- [ ] Exact current-head builds and fixture acceptance, including all outstanding reasoning, knowledge, formation and history cases.
- [ ] Real reasoning input construction, output parsing, foreground context assembly, cue reconciliation, automatic formation admission and full single-file behavioral parity.
- [ ] All four delivery flights and process restart at independent commit boundaries.
- [ ] Equivalent four-file topology and matched-resource comparison against the existing three-file implementation. CI-22 open.
- [ ] Final V37 feedback and V40 sustained workload, CI-21 and CI-23 compatibility, install, restore, upgrade and rollback; real-model/physical gates remain open.

## Continue in dependency order

1. Finish historical cache review and independently verify the source. Obtain an exact checkout by ordinary clone or reconstruct the exact commit tree using the historical Work Mode method and compare every tracked blob and mode. A successful compile is not a substitute for tracing. If compilation remains unavailable, continue independent source work and record that verification is outstanding.
2. Compile both link modes in a scratch directory and run the actual prepared native/runtime fixture runner. Reuse the Audit 769 instructions (available at the starting HEAD's return handoff): `make TARGET=/tmp/r2-phaseg-build/final-r2`, `make COGNITIVE=1 TARGET=/tmp/r2-phaseg-build/final-r2-cognitive`, `python3 tests/r2_cognitive_single_file_test.py`, `python3 tests/r2_cognitive_topology_inventory_test.py`, and `python3 tests/run_cognitive_runtime.py --timeout 360`. Do not run the linked R2 executable. Use the existing snapshot/seed/assembly and fixture procedure rather than bypassing real role initialization. Fix compile/signature/include/namespace/return-value defects, especially Audits 737–822.
3. Verify Audit 819–822 fixtures, the actual 53-root positive reasoning/extended stage/offer save, classification replay, ordinary and cumulative knowledge delivery, formation admission/rollback/replay and native history/inventory restart, mutation, yield and boundary checks. Verify no native callback while a derived write transaction is open and no semantic acceptance from coverage.
4. Finish real reasoning input/output and foreground context ownership. Reconcile comparison cues and automatic formation admission against original production paths. Preserve separate result-before-ack boundaries and the existing three-file default.
5. Implement equivalent four-file topology using the Phase G dependency inventory: explicit reference projection/invalidation for FK and trigger crossings, independent role epochs, exact commits, replay and acknowledgment. Measure semantic equivalence first; only then perform matched resource evaluation, restoration/rollback and sustained integrated acceptance. Do not select a topology prematurely.

Continue substantial dependency-ordered work rather than stopping after one audit. Keep implementation logs current and update this return handoff before the next handoff, reporting the actual final GitHub HEAD. No main merge, production enrollment or deployment, physical R2 launch, allocation redesign, Alternate Self Lab or Living Colors integration.
