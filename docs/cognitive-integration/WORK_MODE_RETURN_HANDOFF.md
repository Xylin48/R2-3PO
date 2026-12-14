# R2-3PO — Work Mode return handoff

**14 December 2026 | P5 Phase G | Audit 870 OPEN — continue at 870i**

Repository: Xylin48/R2-3PO  
Branch: phase-g/migration-resource-evaluation-2026-12-13  
Starting HEAD: `07a8ee51efaa85d13c0c4e5919eb03e1381be99b`  
Latest source/fixture HEAD: `8f301da9925db0373664f36e1ae78707809bf08e`  
Source tree: `59f3ca0c7946272d2bc0f52e8582eebf9f242243`

This documentation commit follows the source HEAD above. Verify actual GitHub ref before editing; never reset to a checkpoint. Preserve newer and local work. Prior 870a-c handoff is retained at the starting HEAD; earlier 863–869 detail at 7c8d8acac6da928061af6bbc1cb550393eb4762a.

## Work performed and verification

Audit 870d-h — 14 December 2026 — P5 Phase G, detached C transaction engine; Audit 870 remains OPEN.
Starting remote HEAD 07a8ee51efaa85d13c0c4e5919eb03e1381be99b; verified before source work. Prior handoff records 870a-c. Latest source HEAD 8f301da9925db0373664f36e1ae78707809bf08e; tree 59f3ca0c7946272d2bc0f52e8582eebf9f242243. Direct git checkout access unavailable (github.com DNS resolution failure); GitHub connector Git-data commits used with independently matched local/remote source blobs and non-force expected-parent branch updates. No reset, checkout replacement, merge or production deployment.

870d 23ff9a3168cb6f48ad0f37aa1f97f6b6feb5025b: r2_ci_prepared_cut.h provides Python-compatible canonical schema/typed row digests, source ACK tail authentication, contiguous target receipt prefix bound to source groups, seed/current row equality, source immediate writer fence and caller transaction validation. Detached 21/21 passed.

870e 2a80489e570fef51e53ed622b746301507d8cabc: r2_ci_prepared_write.h source immediate -> target writer; verifies current cut before and after trusted knowledge callback, authorizer protects mirror/projection metadata and transaction ownership, FK check, target-only commit and source rollback. Swallowed authorization denial, denied commit, deferred FK, contention and cleanup tested. Detached DELETE/WAL 34/34 passed.

870f 2b29989429173a367d58307ec9ea5777fff2dd72: r2_ci_prepared_apply.h binds typed row images, verifies old/new key and images, preserves one-statement REPLACE semantics with exact conflict images and original trigger/FK behavior, scopes mirror gate registration/removal and checks final group images across repeated keys. Detached DELETE/WAL 32/32 passed. Packed local source transfer attempt failed with "Error: distance"; replaced with plain source transfer and independently matched all remote blob hashes before commit. No test failure associated with transfer.

870g 04badfa735fdab42e24606772aa0bb8a2fbbfb2c: r2_ci_prepared_delivery.h r2_ci_prepared_project_next publishes exactly one group with durable target receipt/cursor under source fence and target writer; replay verifies receipt and final images without reapplying. r2_ci_prepared_ack_next independently validates exact committed target receipt and updates source cursor under source writer/target read; final group requires all-row equality. Early ACK, denied target commit, denied source ACK, reopen in separate processes, divergence, bounded multi-group progression, FK refusal and blocked knowledge writes before current cut tested. Detached DELETE/WAL 56/56 passed. Projection stream ACK is not formation queue or workspace ACK.

870h 8f301da9925db0373664f36e1ae78707809bf08e: r2_ci_prepared_source.h and refactored r2_ci_prepared_group.h: single shared group hash; source callback authorization, scoped captured event inserts via pinned SQL capture programs, typed source REPLACE span helper, open marker/group seal/readback. r2_ci_prepared_write_source holds source immediate then target immediate at current cut, stages authoritative source group, applies rollback-only target preview, validates FK and full canonical equality, commits only source while target preview is held, rolls target back; normal delivery and ACK remain separate. Fixture uses real SQL capture encoding on simplified schemas and independent Python digest. No-op, identity, stale callback, denied direct event/span/metadata/commit/pragma, denied source commit, source/target contention, target FK refusal, publish/ACK, replacement side effect once and missing capture trigger with resealed catalog rejected. Detached DELETE/WAL 46/46 passed. Group digest regression 18/18. Four exact committed blobs independently matched.

Combined strict detached regression at latest source: /tmp/r2-a870-source (reconstructed exact source). Each C/Python pair built and run:
  for kind in role group cut write apply delivery source; do
    cc -std=c11 -Wall -Wextra -Werror -g -I. tests/cognitive_prepared_${kind}_runtime.c -o "$kind-fixture" -lsqlite3 -lcrypto -ljson-c
    python3 tests/r2_cognitive_prepared_${kind}_runtime.py ./"$kind-fixture"
  done
Actual results: role 26/26; group 18/18; cut 21/21; write 34/34; apply 32/32; delivery 56/56; source 46/46. Total 233/233 individual checks, of which 189 belong to new fixtures in 870d-h. Separate filesystem fixture rebuilt in /tmp/r2-a870-paths:
  cc -std=c11 -Wall -Wextra -Werror -g -I. tests/cognitive_prepared_store_paths_runtime.c -o fixture && ./fixture
Result: prepared store paths: PASS. All source commits are independently blob-verified. Detached checks are not a full native build or scheduler acceptance.

Decisions/limits: use established Python lock/commit ordering, fail closed, no cross-file atomicity assumption. Source callbacks trusted and native read/model I/O must happen before writer locks. SQL authorization does not distinguish INSERT OR REPLACE from INSERT; route reference replacements through typed helper. Preview executes trusted SQLite-local triggers; external effects not supported. Full schema/catalog, prefix and canonical rows checked; group image list may be quadratic in keys; measure resource cost on equivalent workloads. Historical review continued by inspecting actual registry/revision and Python projection delivery/preview code; full manual pass of all five volumes, logs and Phase G storage evaluation remains incomplete. No actual prepared native clone execution this workload, no both-full-strict-build rerun, no production topology change, live launch, deployment, main merge, Alternate Self Lab or Living Colors. Prior 866/869 results are unchanged historical evidence.

NEXT 870i: integrate actual prepared native callbacks and role-aware scheduler ownership/open. Inspect r2_ci_scheduler_open_native_bound, r2_ci_store_paths.h, r2_ci_scheduler_formation_next_mode, r2_ci_scheduler_formation_accept, r2_ci_scheduler_step and r2.c host. Explicit opt-in four-role paths with reserved-name/identity/lock coverage for all four, preserve default three-role scheduler. Validate actual prepared manifest/schema and recovery at source pending, target committed/source ACK pending, current cut. First exercise actual native registry/revision adapters with source capture/project/ACK; ensure callback PRAGMA/read-only binding compatibility without weakening authorization. Native inputs and model I/O outside locks; authoritative source group then projection, actual formation input-to-offer/adoption, knowledge commit then exact independent queue ACK. Inject actual queue ACK denial, reopen/replay without duplicate formation; distinguish projection ACK from queue/workspace ACK. Continue actual cue/reasoning delivery, stale/missing/denied evidence and fairness, positive 53-root input-to-offer, coordinated whole-set restore, single/four-file semantic parity, full both strict builds and fixtures, matched resource evaluation CI-21/22/23 and V37/V40 acceptance. Do not enable incomplete host path or select storage topology.


## Workbook / acceptance checklist

- [x] Prepared catalog partition, role binding, transaction grouping and exact two-index checkpoint (prior detached coverage).
- [x] Prepared native observation, classification, formation, cues and review fingerprint parity (prior detached coverage).
- [x] Independent prepared queue and workspace acknowledgments with failure/replay fixtures (prior detached coverage).
- [x] Isolated C four-role path preflight, manifest identity and source-group digest groundwork (870a-c).
- [x] Detached C current-cut validation, knowledge writer, typed projection apply, independent projection ACK and authoritative source writer/preview (870d-h; synthetic fixtures).
- [ ] Actual prepared native schema/callback binding and opt-in C scheduler/role-aware lanes.
- [ ] Actual scheduler positive formation offer, exact queue ACK failure/reopen/replay, cue/reasoning fairness and denied/stale/missing evidence.
- [ ] Full whole-set restore, single-file/four-file semantic parity, positive detached 53-root input-to-offer, remaining historical verification.
- [ ] Equivalent-corpus resource comparison, CI-21/22/23 and sustained V37/V40 acceptance.

## Resume discipline

Read READ_FIRST.txt, all five Cognitive Integration volumes, all logs including IMPLEMENTATION_LOG_CACHE.txt and PHASE_G_STORAGE_EVALUATION.md in full; historical manual pass remains open. Prior Audit 866 full strict build modes and 55/55 native fixtures; Audit 869 both strict builds, seven targeted native fixtures, 29 projection tests, prepared split and single-file checks were recorded in the earlier handoff, not rerun here. Do not replace established code with prototypes. Continue substantial dependency-ordered engineering, prioritizing continuation over return handoff. Preserve five native evidence owners, original startup prompt and text/vision model split.

Prior reproducible actual split fixture (not rerun at 870a-h):

```sh
verify_dir=$(mktemp -d /tmp/r2-split-delivery.XXXXXX)
mkdir "$verify_dir/extended"
cc -std=c11 -Wall -Wextra -Werror -g -I. tests/cognitive_extended_semantic_runtime.c -o "$verify_dir/seed" -lsqlite3 -lcrypto -ljson-c
"$verify_dir/seed" --seed-compatibility "$verify_dir/extended" 1
cc -std=c11 -Wall -Wextra -Werror -fPIC -shared -I. tests/cognitive_split_reference_extension.c -o "$verify_dir/split-native.so" -lcrypto
python3 tests/r2_cognitive_projection_group_experiment_test.py --prepared-index "$verify_dir/extended/index" --prepared-queue "$verify_dir/extended/queue" --prepared-native "$verify_dir/extended/native.db" --prepared-workspace "$verify_dir/extended/work" --reference-extension "$verify_dir/split-native.so"
```

At session end replace this handoff, append the implementation log, commit both on this branch, independently verify remote HEAD, and report exact source/test evidence and remaining gates. Never merge main, deploy, launch the complete R2 executable, integrate Alternate Self Lab/Living Colors or select production topology before equivalent workloads are measured.
