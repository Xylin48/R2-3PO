# Phase G integrated native verification handoff — Audit 870tj

Authority: PHASE_G_STORAGE_EVALUATION.md, original G01–G12 and V40 requirements; PHASE_G_SOURCE_OBLIGATIONS.md, fixed 55 criteria; PHASE_G_ACCEPTANCE_CLOSURE.md, fixed 55 execution prerequisite groups (5 E, 12 P, 9 S, 29 B). Source anchor 8d3cdf0b844b53b2774559b8bec411c84209ac01; this audit changes only the existing fixture runner, its regression tests and documentation. Pin the actual branch HEAD after this audit, verify no unexpected source changes, and retain the exact historical baseline d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc. No new acceptance requirement or gate credit.

## Execution ownership

The S entries describe existing runnable prerequisites, not additional source development. Work mode's complete checkout and previously successful PulseAudio-enabled build are the appropriate environment. Do not reconstruct headers, C owner extracts or new detached harnesses to emulate that environment. No physical deployment, production topology choice, main merge or deferred subsystem integration. Use the original existing runners. All native and real-model execution remains unperformed in this audit.

| Existing gate | Groups and exact remaining execution owner | Required retained verdict |
|---|---|---|
| G01 | A1 E retain 870s7–s9; A2–A7/A9 existing compatibility --native-owners --migration-closure, ordinary and sanitizer; A8 existing pending_compatibility (shared G09-A1) | 5 configurations/10 starts, 8 transitions, 3 prefixes/9 starts, 30 native refusals/2 recoveries, 24 derived refusal/recovery pairs, 10 cross-version pending cases; native actions, diaries, distinct duplicate IDs, witness and stopped source |
| G02 | A1/A2 E retain source pins; A3/A4 original integrated native + bound derived initialization; A5–A8 seal and catalog; A9 existing topology, migration inventory and closure tests | All five native and three derived roles, 102 derived table instances, actual compiled dependency programs, exact source/application boundaries matched, native complete, intact seal |
| G03 | A1–A3 prepared_host_runtime; A4 existing single-file binding job, shared G09 | Actual matched one-file host, disabled/rollback, both journal-mode owner cuts |
| G04 | A1–A4 same prepared_host_runtime; A5 reuse G07/G09 ACK evidence | Actual four-role projection, invalidation/restart, matched original host and rollback |
| G07 | A1 E preserve G05 32/32 and G06 26/26 scoped passes; A2–A4 full_native_checkpoint; A5 restore_runtime | Native-only template, 32 ordinary +32 sanitized cases, exact fault chain and relocated executable continuation |
| G08 | A1 shared native template; A2 matched_reasoning repeat 3; A3 mixed_adoption_matrix ordinary/sanitized; A4 compare G03/G04 semantic receipts; A5 real model replay and reviewed ratings | 18 ordinary matched trials; 18+18 adoption trials; 53 assessments/27 synthesis pages and distinct source identities, genuine later contradictory experience and deferred restart; independent quality |
| G09 | A1 pending_compatibility; A2/A11 prepared_host_runtime native capacity and interruption; A3–A9 existing registered runtime jobs below plus shared host and adoption cases; A10 G04 projection_restart | Existing G09.5 handoff matrix, failed commit/changed source/reopen/exact replay/terminal outcome, no lost native rows or fabricated ACK |
| G11 | A1 E retain scoped G10; A2 layout_workload repeat 3; A3 cross_revision_workload paired cache; A4/A5 native_rebuild; A6 real replay/review; A7 reconcile original V40 receipt | 36 delivery trials, 40 paired-cache cross-revision trials at default repeat 2, 9 rebuild trials; actual resources, latency, fairness, backlog, shutdown, accuracy, physical copy costs and failures |

All 50 unclosed prerequisite groups route to the above existing native or model executions. The previously S groups G01-A4/A8, G02-A4, G03-A4, G09-A1/A7/A9, G11-A2/A4 need a complete checkout, not a replacement engineering environment. Their original status remains S until qualifying execution; do not relabel them as intrinsic PulseAudio blockers. Earlier scoped partial evidence is preserved, not counted twice. Source-level verification remains open to concrete defects revealed by the existing contract or execution, not a new exhaustive audit.

## G02 first: integrated startup and catalog

Source-reviewed owner paths at the anchor: Reality.c 3452–3777 (schema/legacy migration, inventory and purchase recovery, persistent clock, location replay, mirrors, wallet readback); Visual.c 1439–1623 (detached links and pending archive restore/publication following committed migration); r2.c 19420–19617 (native storage lock, verify set, Memory/Diary/Log/Sensory/Reward/Reality, native marker, Eyes/Ears/Curl, Visual and existing subsequent owners). Log.c 3066–3171 and r2.c 13644–13651 are the original return-home transition and memory writer entry paths. These source paths do not constitute a native pass. Preserve 870te–ti scoped evidence; do not repeat isolated location, inventory, mirror or Visual probes absent concrete defect. Run original startup, confirm actual return-home writer and foreground/lifecycle, actual archive publication and Life Log acknowledgement wherever the original host acceptance cases exercise them; identify any unobserved requirement as outstanding rather than assuming normal startup proves fault recovery. Record actual original provisioning and bound scheduler witness and native/derived seal. Existing compatibility runner builds exact old/new enabled/disabled binaries, then the migration closure captures the catalog before refusal trials. If a later refusal fails, retain the valid already-published seal and inspect it independently; if an earlier startup fails, retain the failure and continue independent pending/catalog regression tasks. A native-only G07 seal is not a complete G02 derived seal.

## Historical reproduction commands

Use the [current closure sequence](#current-phase-g-closure-sequence) for unfinished acceptance.

Use an absolute newly created private output root outside the checkout, with each named subdirectory existing empty and non-symlink. Preserve stdout/stderr and exit status outside each runner's empty directory; do not pipe away failures. Run ordinary and sanitizer modes independently, not into the same output directory. Record compiler, dependency versions, candidate/baseline, binary hashes, source, exit status, raw databases and sidecars/manifest, model/control transcripts and failed trials. Do not remove output when interrupted; never overwrite an earlier receipt. A fresh directory is required for a retry.

```sh
candidate=$(git rev-parse HEAD)
# out is an absolute fresh private directory, already created outside checkout
mkdir -p "$out"/{compat,compat-san,pending,pending-san,native,native-san,relocated,relocated-san,prepared,prepared-san,matched,adoption,adoption-san,layout,cross,rebuild,rebuild-san,runtime,runtime-san,replay}
python3 -B -m unittest discover -s tests -p r2_cognitive_runtime_plan_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_topology_inventory_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_migration_inventory_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_migration_closure_test.py -v
python3 -B -m unittest discover -s tests -p r2_cognitive_boundary_catalog_test.py -v
python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" --native-owners --migration-closure --output-dir "$out/compat"
# Run independently once the actual stopped candidate seal exists:
python3 "$out/compat/new/tests/r2_cognitive_topology_report.py" --snapshot "$out/compat/initialized-catalog-sealed" --compare-original-runtime --source-root "$out/compat/new" --include-native > "$out/original-catalog.json"
python3 tests/r2_cognitive_pending_compatibility.py --candidate "$candidate" --output-dir "$out/pending"
python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" --native-owners --migration-closure --sanitize --output-dir "$out/compat-san"
python3 tests/r2_cognitive_pending_compatibility.py --candidate "$candidate" --sanitize --output-dir "$out/pending-san"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --output-dir "$out/native"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --sanitize --output-dir "$out/native-san"
python3 tests/r2_cognitive_restore_runtime.py --candidate "$candidate" --output-dir "$out/relocated"
python3 tests/r2_cognitive_restore_runtime.py --candidate "$candidate" --sanitize --output-dir "$out/relocated-san"
python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --output-dir "$out/prepared"
python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --sanitize --output-dir "$out/prepared-san"
python3 tests/r2_cognitive_matched_reasoning.py --candidate "$candidate" --native-template "$out/native/run/native-sealed" --repeat 3 --output-dir "$out/matched"
python3 tests/r2_cognitive_mixed_adoption_matrix.py --candidate "$candidate" --output-dir "$out/adoption"
python3 tests/r2_cognitive_mixed_adoption_matrix.py --candidate "$candidate" --sanitize --output-dir "$out/adoption-san"
python3 tests/r2_cognitive_layout_workload.py --candidate "$candidate" --repeat 3 --output-dir "$out/layout"
python3 tests/r2_cognitive_cross_revision_workload.py --candidate "$candidate" --cache-protocol paired --output-dir "$out/cross" -- --layout-matrix --scenario-mix --restart-before-drain --restart-foreground --concurrent-writes --resource-baseline-window --repeat 2 --drain-observer paired --history 4096 --turns 32 --batch 4 --context 8192 --drain-seconds 180
python3 tests/r2_cognitive_native_rebuild.py --candidate "$candidate" --repeat 3 --history 128 --output-dir "$out/rebuild"
python3 tests/r2_cognitive_native_rebuild.py --candidate "$candidate" --repeat 3 --history 128 --sanitize --output-dir "$out/rebuild-san"
```

Run remaining G09 existing registered jobs, selected against the fixed G09.5 matrix; list the actual registry first. For example, G09-A3/A4/A5/A7 and single-file A4/A9 use these existing names; the source plan also registers formation, knowledge and prepared lane cases. Do not repeat a case already qualified at unchanged owner identity merely to increase totals. Use the new retained-output option for any selected job; keep both modes separate.

```sh
python3 tests/run_cognitive_runtime.py --list
python3 tests/run_cognitive_runtime.py --only cognitive_turn_queue_scan_runtime --only cognitive_consolidation_runtime --only cognitive_workspace_handoff_runtime --only cognitive_reasoning_runtime --only cognitive_single_file_binding_runtime --output-dir "$out/runtime"
python3 tests/run_cognitive_runtime.py --sanitize --only cognitive_turn_queue_scan_runtime --only cognitive_consolidation_runtime --only cognitive_workspace_handoff_runtime --only cognitive_reasoning_runtime --only cognitive_single_file_binding_runtime --output-dir "$out/runtime-san"
```

Real-model replay only when actual fixed model and digest are available, from completed matched cross-revision workload receipts. Record hardware/model/quantization/context and verify actual retained responses. Supply actual model and digest; do not invent them or infer quality from fixture response.

```sh
python3 tests/r2_cognitive_model_replay.py --workload-root "$out/cross/run" --output-dir "$out/replay" --model "$model" --digest "$digest"
python3 tests/r2_cognitive_model_quality.py --workload-root "$out/cross/run" --replay-root "$out/replay" --output "$out/review-unscored.json"
# Independently review the exact evidence and save actual ratings in review-edited.json.
python3 tests/r2_cognitive_model_quality.py --workload-root "$out/cross/run" --replay-root "$out/replay" --review "$out/review-edited.json" --output "$out/review-final.json"
```

## Concrete evidence-retention source correction

The registered G09 runner previously always used TemporaryDirectory in main, removing actual binaries and case artifacts on every exit, including failed jobs. This defeats retained evidence for original registered cases. Added optional --output-dir to the existing runner, using an existing empty non-symlink directory and leaving its content untouched on completion/failure. Default temporary behavior and existing jobs remain unchanged. Existing runtime plan regression module gains checks for explicit success/failure retention, refusal of occupied/missing/symlink paths, and preserving earlier evidence. No new detached harness. Source reviewed, new regression not executed here. The Work mode first command above is the outstanding validation. This is a correction to the existing evidence path, not an extra source criterion.

Completion unchanged: 55/55 source implemented (specific evidence-path correction staged for executable validation), 3/11 scoped acceptance, 5 partial, 3 open, G12 deferred. No new native executable pass or model review.

## Audit 870tl continuation

The previous integrated original-executable verification closed G02. Keep the 870tk proofs and current 55/55 source inventory. The 870tl native-only template and the initialized fault-chain reproduction are in [the retained evidence](evidence/870tl/README.md).

The revision-pinned deterministic route accepts an absolute `--native-template` pointing at the extracted verified native-only snapshot. Use the existing original `--repeat 3 --history 128` invocation. The corpus writer appends the requested 128 turns and a second instance of one turn with an independent native event ID. The timed interval begins at each original executable launch, after assembly. Native seed copy, common checkpoint/restore and layout assembly are measured separately. The script-backed default still uses the original foreground seed. The action/linked-Diary-bearing G07 template must still come from the full native checkpoint driver.

The matched original C owner workload can also use the archived native-only input without a socket. This runner exercises scripted response handling and result delivery through the original C boundaries. The mixed-adoption executable workloads and real-model replay keep their original requirements. For G01, prioritize the original combined compatibility run once the original loopback fixture is reachable, reusing the verified model-independent cases. For G07, complete the action/linked-Diary template and full relocated executable continuation with the original drivers. Use leak-enabled verdicts only when process inspection is available.

The scoped G11 native-history ordinary requirement is now executed at 9/9. Reuse the dated [complete regeneration result](evidence/870tl/README.md#completed-original-native-history-regeneration) for the deterministic history, exact owner receipts, physical byte counts and independent copy costs. The controlled paired V40 measurements and real-model review remain open. G09-A3 through A9 also have their independent owner execution receipts. Keep the full-host interruption and projection/foreground verdicts with their original scripted scope.

## Audit 870tm continuation

G08-A2 has a complete 18/18 original ordinary scripted-owner verdict. Use the [retained common seed and raw matched receipts](evidence/870tm/README.md#original-scripted-owner-reasoning) together with Audit 870tl's first nine cases. Resume the original G01 combined compatibility driver once the loopback fixture is available. Use separately archived planned runs for the G03/G04 prepared host, G07 qualifying action and linked Diary template and relocated restore, G08 mixed adoption, and G09 all-placement interruptions. The original paired G11 runner recorded all 40 planned cold/warm cases and failed before the first case at loopback startup. Resume that same command with the verified historical baseline and the current candidate. Complete leak-enabled and pinned-model verdicts separately from scoped sanitizer and scripted owner receipts.

Reuse the complete [G03-A4 durable child receipts](evidence/870tm/README.md#single-file-durable-child-inventories) for DELETE and WAL. G03-A1 through A3 still require the corresponding original scripted host evidence.

## Audit 870tn continuation

Start from the [integrated source execution record](PHASE_G_EXECUTION_TRACE.md) and [current prerequisite inventory](PHASE_G_ACCEPTANCE_CLOSURE.md#audit-870tn--integrated-source-execution-and-prerequisite-reconciliation). The original G01 combined compatibility command remains the first integrated run requiring loopback. Its exact action, linked Diary, lifetime and refusal verdict follows the preserved initialization and pending-format evidence. The pending-format receipts retain their ordinary and ASan/UBSan scope. Leave the leak-enabled verdict for an environment with a working leak scanner.

The one-file and three-file extended delivery correction matches the existing prepared owner's outage behavior. Review the changed G09.5 delivery edge in the original matched host and interruption runs. Preserve the healthy-input 18 matched reasoning, nine regeneration and 36 delivery trials. The current G08 mixed-adoption runner defaults to 21 cases per build, including the existing deferred-review scenario across all three layouts. The remaining original native and pinned-model operations are listed individually in the ledger.

## Current Phase G closure sequence

Run the operations below from the current branch on an authorized disposable host. Use the existing historical baseline `d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc`, private empty output directories, and the original scripted loopback fixture. The ordinary scripted jobs use the fixture and can run before the pinned Ollama model is accessible. The sanitizer jobs require working leak-enabled process inspection. Record output and exit status for both modes. The older command blocks are historical reproduction references.

| Existing workload | Remaining workbook verdict |
|---|---|
| Combined compatibility, ordinary and sanitizer | G01 exact legacy/current build transitions, scripted dialogue/action/linked Diary, refusal and recovery. |
| Historical/current pending format, leak-enabled sanitizer | The shared G01-A8/G09-A1 verdict. Preserve the 20 ordinary and 20 ASan/UBSan cases already retained. |
| Prepared original host, ordinary and sanitizer | One shared matrix for G03/G04 and G09, with the common source evidence for G08-A1/A4. Retain matched foreground and recurrent cases, exact rollback, projection recovery, failed archive and forced restart. |
| Full native checkpoint and relocated restore, ordinary and sanitizer | G07 qualifying action/linked Diary template and seal, 32 cases per mode on the qualifying template, and exact relocated original continuation. Keep the native-only 32+32 evidence. |
| Mixed adoption, ordinary and sanitizer | G08 original host cases including the existing deferred-review scenario, 21 per mode. Reuse the completed 18/18 owner reasoning trials. |
| Paired cross-revision V40 and separate SQLite profile | G11 uninstrumented controlled timing and independently scoped SQLite transactions and contention measurements. Keep the 36/36 delivery and 9/9 ordinary regeneration evidence. |
| Pinned model replay and independent evidence-bound ratings | Shared G08-A5/G11-A6 and final G11-A7 review of actual outputs, attribution, resources, timing, variance and failure evidence. |

```bash
candidate=$(git rev-parse HEAD)
# out is a new, absolute private directory outside the checkout.
mkdir "$out"/{compat,compat-san,pending-san,prepared,prepared-san,native,native-san,relocated,relocated-san,adoption,adoption-san,cross,sqlite-profile,replay}

python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" --native-owners --migration-closure --output-dir "$out/compat"
python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" --native-owners --migration-closure --sanitize --output-dir "$out/compat-san"
python3 tests/r2_cognitive_pending_compatibility.py --candidate "$candidate" --sanitize --output-dir "$out/pending-san"

python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --output-dir "$out/prepared"
python3 tests/r2_cognitive_prepared_host_runtime.py --candidate "$candidate" --sanitize --output-dir "$out/prepared-san"

python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --output-dir "$out/native"
python3 tests/r2_cognitive_full_native_checkpoint.py --candidate "$candidate" --sanitize --output-dir "$out/native-san"
python3 tests/r2_cognitive_restore_runtime.py --candidate "$candidate" --output-dir "$out/relocated"
python3 tests/r2_cognitive_restore_runtime.py --candidate "$candidate" --sanitize --output-dir "$out/relocated-san"

python3 tests/r2_cognitive_mixed_adoption_matrix.py --candidate "$candidate" --output-dir "$out/adoption"
python3 tests/r2_cognitive_mixed_adoption_matrix.py --candidate "$candidate" --sanitize --output-dir "$out/adoption-san"

v40=(--layout-matrix --scenario-mix --restart-before-drain --restart-foreground --concurrent-writes --resource-baseline-window --history 4096 --turns 32 --batch 4 --context 8192 --drain-seconds 180)
python3 tests/r2_cognitive_cross_revision_workload.py --candidate "$candidate" --cache-protocol paired --output-dir "$out/cross" -- "${v40[@]}" --repeat 2 --drain-observer paired
python3 tests/r2_cognitive_reproducible_workload.py --candidate "$candidate" -- "${v40[@]}" --repeat 1 --drain-observer endpoints --sqlite-profile --output-dir "$out/sqlite-profile"

# model and digest identify the actual pinned model used by the archived requests.
python3 tests/r2_cognitive_model_replay.py --workload-root "$out/cross/run" --output-dir "$out/replay" --model "$model" --digest "$digest"
python3 tests/r2_cognitive_model_quality.py --workload-root "$out/cross/run" --replay-root "$out/replay" --output "$out/review-unscored.json"
# Review actual replies against the retained evidence into review-edited.json before validation.
python3 tests/r2_cognitive_model_quality.py --workload-root "$out/cross/run" --replay-root "$out/replay" --review "$out/review-edited.json" --output "$out/review-final.json"
```

The original V40 timing command leaves profiling off. Volume III §12 and the Phase G opt-in SQLite protocol require transaction and lock observations in a separate instrumented cohort. Use the existing candidate-only matrix to cover disabled, one-, three-, and four-file modes with the matched scenario, foreground and restart controls. Preserve the historical baseline's unavailable instrumented fields and do not pool profiled timings with the 40 controlled uninstrumented trials. The profile observer covers selected actual SQLite calls and default-VFS retry sleep. Retain baseline and candidate model controls for review. G12 remains deferred and requires separate authorization.
