# G08 source transaction phase attribution — 2027-01-02

## Continuity and retained data

Development entry 047cbe080f20357a425952cf6cbb7b1205635ada, handoff 35f215cf04f3b6026eb71f2513de4db416f5f189. Native original source 46eae71a4760a7daeb4e247af809fb5140ec6532; source header cee144adb1a4e2f4a86bb5a0caa2880b838bc25a, delivery b7d85e960bcaad299614cfbc5f679701029aaba4, original scheduler 73d276b52fa0f67b95545457ebc65bd829182c1d. Reuse original authenticated later-cut archive 18099864416 at 52/46 reviews, checkpoint 101 and canonical 9646; do not manufacture a pending group. The prior native diagnostics 53265022561 and 53273820458 remain terminal and independently verified. No full qualification or product-source change.

Raw archives 18452117802 (SHA-256 33e5bc9150e6d722ed091cddefaa20aed37decdbaf718c68d494dd748dc0229c) and 18455559978 (6c7e380994dac93dc6b13511db5610ddab076479a5d4581ca51180f3db914145) were matched to disjoint native dispatch intervals and the following actual sleep interval. The selection-source owner is nested inside the dispatch, and the scheduler uses measured slice elapsed time, so do not add nested scopes or claim a hypothetical changed pause. For all recorded ordinary slices with matching wait rows:

| | Early | Later |
|---|---:|---:|
| Selected-source slices | 105 | 102 |
| Work ms in those slices | 5473 | 8486 |
| Requested wait ms after those slices | 21892 | 33076 |
| Other slices | 202 | 184 |
| Work ms in other slices | 9280 | 16804 |
| Requested wait ms after other slices | 34412 | 58936 |
| All 1-second-capped waits among matched slices | 5 | 15 |
| Selected-source write wall minus thread CPU, ms | 157.395996 | 2482.505261 |

The separate host sleep total includes one additional sleep interval not counted by those ordinary slice rows. Earlier full trace actual sleep 57.331043218 and later 93.041623702 s. Do not infer causal differences across workers. In the later capture, the three ordinary lanes with largest nonselection elapsed-minus-CPU were recurrent maintenance (1/1; 3546.911 ms), recent (4/10; 3034.987 ms), and recurrent historical source (1/4; 2327.867 ms). These are returned-lane measurements, not exclusive storage time.

## Previously retained whole-host traces

Archive 18296246872 SHA-256 f17656f5187eb6ad4bde3f59c45a6e9abea92091d4587818594e590a26e44992, profiles 1 and 2. Verify every ID, parent, sibling, time containment, 80377 and 79284 records, no overflow/error, and partition each dispatch into the union of outermost source_write, knowledge_write, publication and ack scopes plus the residual. This is a disjoint tree walk. Report elapsed minus thread CPU, not a physical lock or disk measurement.

| Lane | P1 off-CPU ms | P1 transaction union off-CPU ms | P2 off-CPU ms | P2 transaction union off-CPU ms |
|---|---:|---:|---:|---:|
| Selected source (1/8) | 5066.92 | 5067.19 | 1303.87 | 1304.09 |
| Recent (4/0) | 3013.68 | 3013.77 | 343.34 | 343.27 |
| Recurrent maintenance (1/1) | 2383.14 | 863.14 | 535.04 | 261.70 |
| Historical source (1/4) | 2360.25 | 2212.80 | 731.64 | 636.46 |
| Projection recovery (2/0) | 611.15 | 611.16 | 96.76 | 96.78 |
| All dispatches | 13629.740 | 11943.001 | 3236.380 | 2823.972 |
| Excluding selected source | 8562.815 | 6875.814 | 1932.508 | 1519.878 |

Transaction owner union accounts for 87.62% and 87.26% of all dispatch elapsed-minus-thread-CPU; outside selection 80.30% and 78.65%. Negative sub-ms residuals reflect clock boundary/order measurement, not negative waiting. Recurrent maintenance's remaining 1520.0 and 273.34 ms are mostly in exclusive queue_maintenance scope, which does not identify the actual queue claim/ACK or workspace storage operation. Historical source residual 147.45 and 95.18 ms largely in source_history. This evidence does not discriminate BEGIN from COMMIT.

Earlier VFS source run 52706164352 ZIP 18222249299 SHA-256 dd1397738e524feb0d74c054bf2f99ea042052bfb0b53d542ad02259372a6176 (verified ZIP CRC) directly measured 241 selected source commits, 2014.707315 ms elapsed, 1898.855250 ms sync, 100.303483 ms delete; 94.25% sync. Separate publication/ACK ZIP 18241818890 SHA-256 0d7188f99dd40236600fef353820854d11b642ee3db97f7438438a03c6974086 (verified ZIP CRC) measured 241 publication and ACK operations in a different execution. The earlier slow sync result does not identify the cause of the uninstrumented slow later cut.

## Actual original source-phase diagnostic and independent recovery

Branch phase-g/experiment-g08-source-write-latency-2027-01-02. Timing overlay ba54cbd782c1aa97fe70c6f84ec9635257300f2e, launch 61f5663903453ae679b0b6af1db9951367e238d8, run 53277506916 producer 164992338817. Original source and target reservations, stage/callback, preview, cut/role authentication, commit, target rollback, source release, publication and ACK calls preserved. The added timing scopes are active only within the original scheduler dispatch or nested selected-source step. Original 120 s diagnostic bound, 4 s model cadence, original scheduler pause and proof policy retained. Artifact 18457816103 (4,137,577 bytes), SHA-256 d91caab262cba3b1202a26e6eb96cd8ca9b7d2dcceaefcfed0c203014e73d05a, 33 entries, ZIP CRC and binary identity rechecked locally. Binary cf00871976eacec6a03020e9d3fc0709cdfba927e347517ccea947851242d519. Actual native exit 0, no sanitizer diagnostics, exact third receipt first visible at 46.267840435 s. Three model reasoning requests only. Same final receipt tuples (101,47,65,1,1), (102,48,66,1,1), (103,49,67,1,1), [52,49], checkpoint 104, native corpus unchanged, head/applied/ACK10266 digest 62255d75276d4231e1ab0f42313603da0cc3451c22dad9b51d7350f614c8a0e1. No synthesis, audit, decision or separate qualification credit.

Original separate reader 164993231346 independently recomputed all three refresh and receipt results; retention push failed non-fast-forward because the reader-script commit 49c813d2cb6e83d47c1583bdf31e5a6a23f79bee landed while it ran. Preserve that failed job, not a source failure. Do not force push or rerun producer. Corrected read-only independent run 53278020868, job 164993992075, launch a30b64528c755a1c9579f011bd637944811e7499, terminal success. Retained Git 647e3612045fe39980b05f005cbd358453da5cd1, directory readback-53277506916-53278020868-1, original ZIP and metadata, reader logs, ordinary-lane-readback.json 7a3ac0b1b119a1d55bf09642ac33511db83dd57b, source-phase-readback.json 3adf4726db2eea413e36dc40d3106e51aa07c4b3. No producer rerun. Independent phase reader and separate local parser agreed exact totals for 9750 owner records, 756 roots, 676 dispatches, 268 slices/waits.

| All observed native dispatch owners | Calls | Wall ms | Thread CPU ms | Wall minus CPU ms |
|---|---:|---:|---:|---:|
| Source writer | 370 | 1912.959 | 1747.828 | 165.131 |
| Target publication | 272 | 1236.655 | 1133.873 | 102.781 |
| Source ACK | 318 | 574.828 | 473.731 | 101.097 |
| Selected-source writer (nested subset) | 102 | 593.195 | 545.623 | 47.572 |

All 370 source commits accounted for 164.893654 ms elapsed-minus-thread-CPU of 165.130877 ms total source writer (~99.86%); the combined source and preview BEGIN phases accounted for 0.236820 ms off CPU. Selected subset 47.475380 of 47.571644 ms (~99.80%) inside COMMIT, source/target BEGIN 0.029976/0.033236 ms. Source staging (including actual callback) and preview are essentially CPU-bound on this execution. All publication and ACK off-CPU likewise measured almost entirely inside their independent commits; small clock-boundary effects, not negative physical wait. No source-write tail over 50 ms; maximum all-source write elapsed 10.320504 ms, maximum source COMMIT elapsed 1.284583 ms. Selected source commit median .625769 ms, max .993555 ms. The 268 matched ordinary slices requested 36.336 s and slept 36.364017535 s. The initial prompt-prefixed wait (`R2> G08_WAIT`) has no ordinary slice row; including it gives all 269 waits, 37.336 s requested and 37.364163395 s actual sleep; three refresh windows 14.188996164, 12.987581143, 13.232142765 s. These are fresh observations under more instrumentation on a different worker. The earlier slow later-run source tail did not recur; do not claim a controlled speedup or assign that historical tail to sync based only on this fast run. No current source defect established.

## Next unresolved scope

The actual source writer is not waiting on reservations or preview/callback CPU in this fast trace; the transaction commit boundaries account for the measured off-CPU component. The separate earlier forwarded VFS evidence directly establishes sync-dominant tails on that worker only. The unmeasured queue-maintenance residual is distinct from source/target/ACK scopes. Inspect actual queue/workspace/knowledge storage I/O at the native dispatch boundary, using role-tagged forwarded VFS operations with no journal/sync/lock policy changes and bounded buffer rather than per-I/O output. Prefer a new diagnostic only if retained raw evidence cannot supply those role-level operations. Same authenticated original cut, exact expected receipts and independent lineage, unchanged cadence and 900 s qualification. Do not repeat the finished source phase diagnostic or previous cue-read optimization. Do not promote source or grant formal closure from short continuation results. Original accounting unchanged 55/55 source, 28/28 repairs, 41/42 individual, 39/42 matched, 9/11 formal; G08-A3/A4/A5 and G11-A3/A6/A7 open, G12 deferred.
