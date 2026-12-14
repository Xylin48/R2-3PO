# R2-3PO Work Mode return handoff

December 13, 2026 · P5, Phase G · Audit 862. Resume at **Audit 863**.

| Checkpoint | Verified identity |
|---|---|
| Repository | `Xylin48/R2-3PO` |
| Branch | `phase-g/migration-resource-evaluation-2026-12-13` |
| Starting HEAD | `ebc79c39c436635d3d8b18cb226fc02b1e75b6bb` |
| Starting tree | `59fefee26076bfefb3b28838ee0fbe8fc8b52d71` |
| Latest source and fixtures | `254392cd1f27845a7313f4433bef855bc5918823` |
| Latest implementation-log commit | `5a30db47ac224b0d8b7d16c07b5627b5172e515b` |

Resolve the actual branch ref before continuing. The prior Audit 854 handoff is available at the starting commit. Read `READ_FIRST.txt`, all five workbook volumes, the implementation logs and Phase G scope. Full historical cache-log and workbook review remains unfinished. Do not treat that historical reading as covered by this session's scoped source review.

## Completed audits

| Audit | Commit | What changed |
|---|---|---|
| 855 | `f0fc734a63f9c11c4d06d4a4770dd1c0b2e908fd` | `tests/r2_cognitive_split_role_experiment.py`, split assembler, grouped capture/delivery and tests now bind the full catalogs and independent placement with a durable external manifest. Entry points validate role, catalog and cursor lineage. Wrong role, mismatched assembly and independently rewound knowledge are refused. |
| 856 | `d3e0ee3d55e57c991753f599217994e721d944f4` | Added `write_current` to grouped delivery and mirror triggers to split role assembly. A source-then-target fence keeps writes at a common acknowledged cut. SQLite callback policy prevents projection writes and early commit. The temporary mirror grant is scoped to projection and preview. |
| 857 | `cbd57cc29968dc258baf286622b9b859ffb42127` | `r2_ci_episode_sqlite.h` separates read-only canonical lookup from the original allocation path. `tests/cognitive_split_reference_extension.c` invokes the actual production statements inside prepared source and knowledge fixtures. An aborted source allocation rolls back, and one exact reference survives projection and reuse. |
| 858 | `d3ee2c80e0cf8abbee12a30237d25c281fbefac5` | `r2_ci_registry.h` and `r2_ci_revision.h` expose the original owner and revision SQL as transaction-owned stores. The legacy wrappers retain their native read, observation CAS and commit. The fixture invokes both C stores in one source group. |
| 859 | `1887c456e678fe103302132f20b3d93ed72b2609` | Prepared fixtures terminate real subprocesses at three commit boundaries in both DELETE and WAL. Reopen verified source rollback, target rollback, and replay of a durable target receipt before ACK without repeating the mutation. |
| 860 | `af6f4752943a4fedb66b687c19426415b4195b5a` | `tests/r2_cognitive_split_restore_experiment.py` checkpoints the two index roles under one acknowledged cut, seals the image digests, and restores the exact caller-selected cut into a private directory. The WAL fixture verifies rollback to an earlier selected split checkpoint and rejection of lag, wrong cuts and changed bytes. |
| 861 | `848aefcfe5eaff5bb134f4ec004b516735e25c04` | Prepared split seal includes per-table trigger order. Reordering identical DDL left the sorted catalog hash unchanged but now fails the role check. Reassemble earlier detached formats for format 3. |
| 862 | `254392cd1f27845a7313f4433bef855bc5918823` | `r2_ci_candidate.h` exposes the original idempotent candidate SQL with mirror-only reference resolution for a fenced knowledge caller. The actual C fixture rejects a missing endpoint, then publishes and retries a candidate at the exact projected reference ID. Legacy candidate code keeps source allocation semantics. |

## Verification and remaining boundaries

On the exact Audit 858 source archive at `/tmp/r2-a858-verify.vq4Et6`:

```sh
make TARGET=/tmp/r2-a858-verify.vq4Et6/r2-legacy
make COGNITIVE=1 TARGET=/tmp/r2-a858-verify.vq4Et6/r2-cognitive
python3 -u tests/run_cognitive_runtime.py --timeout 360
```

Both Makefile builds passed. The full detached native suite passed 55/55 at Audit 858. The Audit 862 candidate change has separate exact-head verification below.

The Audit 862 source archive at `/tmp/r2-a862-verify.bEm6v9` used both Makefile targets, with executables contained in that temporary directory. Both strict link modes passed.
The exact-head native candidate fixture, assembly tests (4/4), topology tests (8/8), and isolated projection tests (29/29) passed. Formation, candidate history, cue reconciliation, owner registry and source revision fixtures also passed at the same head.
Exact prepared verification can be reproduced from the current source without older scratch:

```sh
verify_dir=$(mktemp -d /tmp/r2-split-verify.XXXXXX)
mkdir "$verify_dir/extended"
cc -std=c11 -Wall -Wextra -Werror -g -I. tests/cognitive_extended_semantic_runtime.c -o "$verify_dir/seed" -lsqlite3 -lcrypto -ljson-c
"$verify_dir/seed" --seed-compatibility "$verify_dir/extended" 1
cc -std=c11 -Wall -Wextra -Werror -fPIC -shared -I. tests/cognitive_split_reference_extension.c -o "$verify_dir/split-native.so" -lcrypto
python3 tests/r2_cognitive_projection_group_experiment_test.py --prepared-index "$verify_dir/extended/index" --reference-extension "$verify_dir/split-native.so"
```

The prepared fixture covers original dependencies/cascades, manifests and ordered catalogs, write freshness and no competing allocation, real process interruption, paired checkpoint restore and real compiled C statement execution on their roles. The restore fixture covers the two prepared index roles and one explicitly selected acknowledged cut. It is separate from a full consistent restore of workspace, queue and native evidence. No full R2 process, physical host launch, deployment, main merge or production topology switch.

## Continue in order

1. **Audit 863** starts at the C evidence/classification and cue functions `r2_ci_candidate_add_lineage_tx`, `r2_ci_candidate_cues_add_tx` and cue reconciliation. Continue the split projected-key path from candidate endpoints. Prepare references on the authoritative source, wait for their committed cut, recheck native receipt identity, and use lookup-only code inside the fenced knowledge transaction. Never hold a target transaction across native I/O.
2. Wire equivalent bindings through actual C coordination and scheduling. Keep source version, generation, observation and ownership checks, and preserve compatible role behavior in default topology. Separate native owner/revision preparation and CAS from grouped publication. The new C fixture invokes exact publication statements but does not schedule those wrappers in the four-role runtime.
3. Carry the restore contract across workspace and queue and the five native owners. Reconcile checkpoints, interruptions and prior generations under the full staged workflow. Review all still-unverified historical behavior, including the detached positive 53-root offer and all four delivery flights.
4. Run matched CI-22 resource and semantic evaluation only after equivalent behavior is established. Finish installation, rollback, CI-21/CI-23, V37 later feedback and V40 sustained operation at their required scope.

## Phase G checklist

- [x] Prepared 15/38 split and its exact compiled FK/trigger placement.
- [x] Sealed prepared index pairing, mirror-only knowledge write fencing, grouped projection and independent ACK.
- [x] Real C reference/owner/revision publication and candidate creation through the prepared fixture.
- [x] Paired index-only checkpoint restore and six detached process interruption cases.
- [ ] Complete native split scheduling, evidence/cue paths, full cross-role restore and semantic equivalence.
- [ ] Full historical review, remaining single-file parity, matched resource comparison and CI-21/22/23 and V37/V40.
