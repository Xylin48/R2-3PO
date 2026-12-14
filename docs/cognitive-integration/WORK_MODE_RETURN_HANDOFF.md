# R2-3PO Work Mode return handoff

P5, Phase G · Audits 863–869 complete at the scoped implementation and verification level. Resume with **Audit 870**.

| Checkpoint | Verified identity |
|---|---|
| Repository | `Xylin48/R2-3PO` |
| Branch | `phase-g/migration-resource-evaluation-2026-12-13` |
| Audit 863 starting HEAD | `a9ed6126043d03d43b456c7c1296cc0fb3926a8c` |
| Audit 863 starting tree | `26e5806f8e3d9d523dd312644e65fa29006e6e2c` |
| Branch tip verified before this handoff refresh | `392afd82562f79938e4584103031fc60e1481f63` |
| Latest source and fixture commit | `370991eeff8c85c851f27358b4504a822eff3d22` |
| Latest implementation-log commit | `41644db7e2bd253eead4d9fefa1b3aa8061ddb15` |

The previous Audit 862 return handoff remains in Git at the Audit 863 starting HEAD. This refresh changes documentation only. Resolve the actual branch ref before changing files. Read `READ_FIRST.txt`, all five workbook volumes, all implementation logs (especially `IMPLEMENTATION_LOG_CACHE.txt`) and `PHASE_G_STORAGE_EVALUATION.md`. The complete historical manual read-through remains unfinished.

## Completed audits

| Audit | Commit | Implementation and verified behavior |
|---|---|---|
| 863 | `7a2be786dcccb8354c1a1ec40ad7cf1084a0f60e` | `r2_ci_candidate.h` now routes classification maintenance through projected reference lookup and exact owner/root/source receipts when a knowledge binding is supplied. Tested future and obsolete observations, repeat delivery and missing-ref retry. |
| 864 | `61052b743889d38dac2fac8b8af935269adbc88a` | `r2_ci_formation_result.h` and `r2_ci_candidate_cues.h` use the external consolidation identity and projected IDs. Retained original observations and quote spans, yes/no-proposal replay, cue provenance and no classification side effect were exercised. |
| 865 | `ac2e5dab61b563f94d641f7414af83819bdbcc3b` | `r2_ci_cue_reconcile.h` separates scheduler visits/bootstrap from candidate publication. A late missing historical reference rolls back cue materialization and event progress without undoing the visit. Tested continued round fairness and idempotent retry. |
| 866 | `a85616d08a4d094e48db135f72b4ededbe06c49b` | `r2_ci_formation_ack_projected_tx` independently acknowledges the real prepared queue only after finding the exact committed knowledge receipt. Tested early refusal, wrong queue, denied ACK, reopen and null-proposal replay. |
| 867 | `66315c9216a3956aec926f7578e99a405a4aa85b` | `r2_ci_registry.h` and `r2_ci_revision.h` separate unlocked native preparation from grouped publication with complete prior receipt compare-and-store. Real prepared native SQL confirmed that a same-observation digest change invalidates the plan and rolls back a staged owner change. |
| 868 | `2ea34b76c0809d71b486ccf1905b979892755c9d` | `r2_ci_delivery.h`, `r2_ci_concept_review.h` and `r2_ci_inventory_native_state.h` carry externally pinned target/journal tokens through prepared knowledge review. The populated original and split reviews hash identically at the same cut, including after a native revision. |
| 869 | `370991eeff8c85c851f27358b4504a822eff3d22` | `r2_ci_reasoning_pending.h` and the detached single-file adapter share observed classification publication. The split uses projected lineage and acknowledges the exact independently committed append in the prepared workspace. A changed unclassified basis prevents publication, and denied ACK replay leaves one classification. |

Every audit extends the same compiled fixture in `tests/cognitive_split_reference_extension.c` and the prepared Python suite in `tests/r2_cognitive_projection_group_experiment_test.py`. The prepared tests use actual native/schema code and four detached roles. Their retained decisions are controlled fixture inputs. The live four-role scheduler, model invocation and full lifecycle remain to be integrated.

## Verification

- Audit 866 exact archive `/tmp/r2-a866-verify.DMCyHt` built both Makefile modes, and `python3 -u tests/run_cognitive_runtime.py --timeout 360` passed **55/55**. The complete run predates Audits 867–869.
- Audit 869 exact archive `/tmp/r2-a869-verify.o0zD5h` built both Makefile modes. Seven targeted native fixtures passed (registry, revision, candidate, formation, comparison cue, extended inventory and reasoning), plus assembly **4/4**, topology **8/8**, isolated projection **29/29** and the populated split/queue/native/workspace exercise. The real prepared single-file binding and 53-root extended transfer suites also passed after the shared reasoning refactor, including sweep restart and exact acknowledgement.
- Both builds used `make TARGET=...` and `make COGNITIVE=1 TARGET=...`. Fixture compiles used `cc -std=c11 -Wall -Wextra -Werror -g -I. SOURCE -o OUTPUT -lsqlite3 -lcrypto -ljson-c`. For the two prepared single-file scenarios, compile `cognitive_single_file_binding_runtime.c`, `cognitive_single_file_prepare.c` and `cognitive_extended_semantic_runtime.c`, then use `run_prepared` and `run_extended_delivery` from `tests/r2_cognitive_single_file_runtime.py` with a new temporary root and 360-second timeout.
- The native binaries were linked only. There was no linked R2 launch, physical R2 action, deployment, main merge or storage topology selection.

Fresh prepared split fixture:

```sh
verify_dir=$(mktemp -d /tmp/r2-split-delivery.XXXXXX)
mkdir "$verify_dir/extended"
cc -std=c11 -Wall -Wextra -Werror -g -I. tests/cognitive_extended_semantic_runtime.c -o "$verify_dir/seed" -lsqlite3 -lcrypto -ljson-c
"$verify_dir/seed" --seed-compatibility "$verify_dir/extended" 1
cc -std=c11 -Wall -Wextra -Werror -fPIC -shared -I. tests/cognitive_split_reference_extension.c -o "$verify_dir/split-native.so" -lcrypto
python3 tests/r2_cognitive_projection_group_experiment_test.py \
  --prepared-index "$verify_dir/extended/index" --prepared-queue "$verify_dir/extended/queue" \
  --prepared-native "$verify_dir/extended/native.db" --prepared-workspace "$verify_dir/extended/work" \
  --reference-extension "$verify_dir/split-native.so"
```

## Audit 870 starting point

- Trace `r2_ci_scheduler_open_native_bound` and store-path validation into the recurrent lane dispatch. The current host opens workspace, queue and one index. Start with an explicit opt-in scheduler entry backed by the prepared episodic/knowledge pair, keeping the default three-file path intact.
- Exercise one complete bounded cycle first. Admit or resume a real prepared formation offer, resolve native inputs outside writer locks, project source transaction groups, commit the knowledge result, then acknowledge the exact queue receipt. Verify reopen and replay after an injected ACK failure. Route cue visits and reasoning acknowledgement through the same established role boundaries as subsequent lane work.
- Before lifting any verification gate, distinguish detached adapter coverage from scheduler-level behavior and the eventual native host run. A successful prepared 53-root transfer starts after the offer/adoption boundary and leaves the positive detached input-to-offer path open.

## Continuation order

1. **Audit 870** begins at scheduler placement. `r2_ci_scheduler_open_native_bound` in `r2_ci_scheduler_runtime.h`, `r2_ci_store_paths.h`, and the host call in `r2.c` still own the original work/queue/index set. Build an explicit opt-in prepared scheduler path with distinct episodic and knowledge ownership, validated manifest and cut, and no layout change to the default. Route formation publication/replay, cue visit/application, and reasoning receipt delivery through the verified caller-owned boundaries. Keep native source/model I/O outside the role writer locks.
2. Verify end-to-end scheduler behavior for a missing reference, an unavailable source, obsolete retained premise, denied destination commit, denied ACK, pending-queue/workspace fairness, and retry after reopen. Move other knowledge publication/delivery lanes only once the same receipt semantics and ordering are established. The materialized split currently exposes validated transaction helpers; it does not provide the full scheduler orchestration.
3. Complete whole-set restore with workspace, queue, four cognitive role identities and five native owners. Include the positive detached 53-root input/offer/adoption and remaining four independent delivery flights in the parity work. Complete historical workbook/cache review.
4. Run matched semantic and resource workloads only once comparable end-to-end paths exist. Sustain and measure CI-21/22/23 and V37/V40 at their actual approval and deployment scopes.

## Phase G checklist

- [x] Prepared catalog partition, role binding, transaction grouping and exact two-index checkpoint.
- [x] Prepared native observation, classification, formation, cues, and review fingerprint parity.
- [x] Independent prepared queue and workspace acknowledgements, with failure/replay fixtures.
- [ ] Opt-in C scheduler and full role-aware lane integration.
- [ ] Full whole-set restore, single-file/four-file semantic parity and remaining historical verification.
- [ ] Equivalent-corpus resource comparison, CI-21/22/23 and sustained V37/V40 acceptance.
