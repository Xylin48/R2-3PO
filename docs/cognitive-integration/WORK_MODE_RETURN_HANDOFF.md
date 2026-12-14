# R2-3PO Work Mode return handoff

December 13, 2026 · P5, Phase G · Audit 854 complete in scoped detached verification. Start **Audit 855**.

| Checkpoint | Verified identity |
|---|---|
| Repository | `Xylin48/R2-3PO` |
| Active branch | `phase-g/migration-resource-evaluation-2026-12-13` |
| Starting HEAD | `fda891188105d14e8cc73df8b6aadbeb3ea9156c` |
| Reconstructed starting tree | `70b1ee3a997685ebbc9a707a3d6e130ef74458f3` |
| Latest source and fixture commit | `19439c8791fb19e0300312196dd535ad503b99e4` |
| Latest implementation-log commit | `6b9fc1e29c0a6886cd5eb908f1f93273a84d9e98` |

The commit containing this handoff follows the log commit. Resolve the actual branch HEAD first and advance from it. The previous return handoff is preserved at the starting HEAD. Consult the five workbook volumes, `READ_FIRST.txt`, the implementation logs and `PHASE_G_STORAGE_EVALUATION.md`. The complete historical read-through, particularly the cache log, remains open.

## Completed audits

| Audit | Commit | Scope and result |
|---|---|---|
| 849 | `6b9fc1e29c0a6886cd5eb908f1f93273a84d9e98` (evidence) | Exact Audit 848 source tree reconstructed and matched, both strict builds and the full detached native verification passed. No edits to production C. |
| 850–851 | `5ccffc8b93eab08ea1bf51b4fd86d60150fa9588` | Extended the two existing projection modules and added group capture, delivery and tests. Sealed exact transaction boundaries with source mutations, made destination apply and receipt atomic, separated acknowledgment, and fenced detached semantic reads at a matching current cut. |
| 852 | `ad4c1090e7ecd62755ba7a82564c1e9d517e8847` | Updated group capture/delivery and tests to preserve typed canonical REPLACE as one original SQLite statement. Real prepared index exposed that a plain replayed DELETE failed the FK before the corresponding INSERT. BEFORE INSERT also needs the true conflict row for inventory invalidation. |
| 853 | `2c17914b5648b6d43b7a85bbfbbbc56ff5b1ddae` | Added rollback-only target FK preview to the group writer and tests. Source then target writer reservations protect the check through source commit, while normal projection still owns destination publication. Checked deferred constraints independently of the rollback. |
| 854 | `19439c8791fb19e0300312196dd535ad503b99e4` | Added `tests/r2_cognitive_split_index_experiment.py` and extended the prepared regression in `tests/r2_cognitive_projection_group_experiment_test.py`. Assembled the populated 15/38 split with three knowledge mirrors, exact local DDL and all 15 FK edges. Relocated 17 trigger programs with 79 crossing accesses and checked exact SQLite-resolved dependencies. |

Source paths to resume include `write_group` and `stage_group_tx`, `replace_reference`, `project_next`, `acknowledge_next`, `read_current`, `write_reference_group`, and `assemble_index`. The role-dependent prepared test is `exercise_prepared_index`. `PHASE_G_STORAGE_EVALUATION.md` lists the grouped dependencies and distinguishes the two CASCADE edges from the other thirteen NO ACTION edges.

## Reproducible verification

The local HTTPS Git operation could not resolve GitHub. The workspace's prior checkout was dirty on another branch and was left untouched. Reconstructed from the Audit 760 snapshot, overlaid the files reported by GitHub comparison, verified blob IDs, and matched tracked paths and modes to the exact remote tree. The two Makefile results below came from that reconstructed checkout. GCC 15.2.0, SQLite 3.46.1, OpenSSL 3.5.5, libpulse 17.0, libcurl 8.18.0 and json-c 0.18 were available.

```sh
make TARGET=/tmp/r2-phaseg-a849-1797221722446/final-r2
make COGNITIVE=1 TARGET=/tmp/r2-phaseg-a849-1797221722446/final-r2-cognitive
python3 tests/r2_cognitive_single_file_test.py
python3 tests/r2_cognitive_topology_inventory_test.py
python3 -u tests/run_cognitive_runtime.py --timeout 360
```

Both link modes exited 0. Assembly 4/4, topology 8/8, native fixtures 55/55. No linked R2 executable or physical R2 was started. Separately compiled the prepare, binding and extended seed executables with `cc -std=c11 -Wall -Wextra -Werror -g -I. SOURCE -o OUTPUT -lsqlite3 -lcrypto -ljson-c` and ran the actual prepared and extended binding fixture functions. The latter used a real 53-root pending compatibility fixture and verified transfer, sweep restart, publication and independent source acknowledgment. Native source and build inputs are unchanged since the verified starting tree.

```sh
python3 -m py_compile tests/r2_cognitive_projection_group_experiment.py tests/r2_cognitive_projection_group_delivery_experiment.py tests/r2_cognitive_split_index_experiment.py
python3 -m unittest discover -s tests -p 'r2_cognitive_projection*_test.py'
python3 tests/r2_cognitive_projection_group_experiment_test.py --prepared-index /tmp/r2-a849-prepared.dTEATb/extended/index
```

Compilation and all 29 isolated projection tests passed. The populated prepared split matched the original index on dependent DELETE refusal, same-ID REPLACE, retained canonical rows, grouped native revision/observation changes, history/inventory/audit witnesses and cascading inventory membership. The first attempt to replay a same-ID REPLACE as bare row events failed with FOREIGN KEY constraint failed and established the source/target mismatch. The statement-aware fixture passed thereafter. The first split-fixture run accidentally attempted a knowledge table lookup on episodic. The fixture now obtains the test reference from the unsplit baseline. The prepared output directory can be recreated if temporary files expire:

```sh
fixture_dir=$(mktemp -d /tmp/r2-phaseg-prepared.XXXXXX)
mkdir "$fixture_dir/extended"
cc -std=c11 -Wall -Wextra -Werror -g -I. tests/cognitive_extended_semantic_runtime.c -o "$fixture_dir/seed" -lsqlite3 -lcrypto -ljson-c
"$fixture_dir/seed" --seed-compatibility "$fixture_dir/extended" 1
python3 tests/r2_cognitive_projection_group_experiment_test.py --prepared-index "$fixture_dir/extended/index"
```

Every staged source tree was checked against the corresponding GitHub tree. No tested physical layout was selected for production. No main merge, live launch, deployment, model/startup change, Alternate Self Lab or Living Colors integration occurred.

## Continuation order

1. Begin Audit 855 with a durable paired-role manifest, exact reopen/replacement checks, independent role identity and placement, and catalog binding beyond the three canonical mirror schemas. The current assembler verifies external hashes at enrollment. Existing group delivery does not continuously bind the full split role catalog.
2. Trace actual C canonical writers and activate the typed grouped writer at all applicable call sites. The detached `write_reference_group` preview protects anticipated FK failures only when the approved writer owns both roles and pure SQLite-local programs. Prevent the knowledge role from allocating canonical IDs independently and protect projected tables from writes outside projection. Cover deletion, identity rewrites, exact REPLACE routing, replays and recovery after either commit with actual C-owned transactions. Establish a write-side freshness fence. Keep native evidence owners unchanged.
3. Verify all 15 FK behaviors and all relocated trigger programs across populated candidates, inventory and later changes, sealed restore, process interruption, and writer contention. Current prepared fixture covers selected original statements and witnesses. Both detached modules use conservative schema checks, receipt-prefix scans and whole-cut hashes; preview adds an extra application pass and writer reservation.
4. Finish the positive detached 53-root reasoning-input/offer path, ordinary and cumulative end-to-end learning, all four delivery flights with independent interruption, populated comparison-cue fairness and restart, and remaining manual Audit 819–843 and historical-log review. The pending 53-root transfer fixture and native suite results do not establish those complete paths.
5. Run CI-22 comparisons across the default three-file, experimental single-file, experimental four-file and disabled baseline only after relevant equivalence. Complete CI-21/CI-23, V37/V40, rollback/restore, sustained/resource and authorized release evidence.

## Workbook status

- [x] Strict builds and 55 native fixtures at the exact verified native source.
- [x] Detached source grouping, atomic target receipt, separate acknowledgment and restart replay.
- [x] Prepared 15/38 split, all compiled dependency placements, and selected original FK, history, inventory and audit behavior.
- [ ] Durable four-role identity and placement, authoritative C writer routing and semantic write fence.
- [ ] Full single-file and four-file parity, all four independent delivery flights and positive 53-root detached offer.
- [ ] Complete historical reading, equivalent-resource comparison, CI-21/22/23 and sustained V37/V40 acceptance.
