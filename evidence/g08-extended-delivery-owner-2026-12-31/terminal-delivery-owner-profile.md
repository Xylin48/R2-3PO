# G08 extended delivery owner profiling

2026-12-31, America/New_York. Original pending-operation replay with post-stop independent readback.

## Exact workload and evidence

Both arms began with independent byte-identical native copies of the single authenticated Control 2 workspace from input artifact 18366111820, raw SHA-256 `88dcf6cb7cc19fdf68a62de25ec698a773900c469598c4956776d6961a53e77a`. Entry head/ACK/applied 13871 and current canonical rows verified, 4230 native conversations, receipt 135/checkpoint 136 pending, 80 independently verified source frames and six byte-exact destination frames. The original 105 assessment and 27 synthesis records were carried forward. Before native execution, verify the original ZIP/CRC, stopped tar, prior binary, transport and page/assessment chain, held manifest, operation identity, all nine SQLite integrity/FK pairs and exact retained clone inventory.

Native producer `177b30bea9136818815e8a20bf03c5addd5e5bca`, run 53060259849/job 164303275675, leak-enabled ASan/UBSan, original runtime and four-second interval from control `46eae71a4760a7daeb4e247af809fb5140ec6532`. Exact scheduler blob `73d276b52fa0f67b95545457ebc65bd829182c1d`. Serial exact control then timing-only overlay on one worker. Bound 180 seconds per arm or first observation of exact publication and applied acknowledgement. Original scheduler pacing, allowance, finite rounds, reservations, evidence, and commit/rollback checks preserved. Zero model attempts or foreground queries during these arms. This is a narrower resumed diagnostic than the original qualifying workload.

Full provider artifact 18369322399, 8,591,357 bytes, SHA-256 `3ee96504b85b5256976fb70451f6212fad27d9807ec8f7b9e6d58012daea6142`, durably retained in Git `d946f9175330d12558ec7dd70e204475f249860e`. Independent raw-trace/stopped-store recheck `independent-delivery-readback.json` blob `de61e8a81cbcc44832711ecf133e29ebb7710d3e`. Control stopped tar `9ab4316fd8c91e39641b730e9f628d7929347a016218f4817f9a4fbc0ee5e039`; profiled stopped tar `26c61cd5b9f2ced2b06b0185cb168ff279e91740094e0623cea5571f46c12595`. Control binary `9ddfdfab866290a1aaeaf8ebb757fafef1e585ae70df66c21d0c607a510b2c56`; profiled binary `99051e58a898b5f713c050bcc6049f9481268265879b8ca22b05ebd7e44238f4`. Both native exits 0; 18 integrity and 18 FK checks; no sanitizer diagnostics. Prior source artifact and first, seven and full synthesis results are terminal.

## Durable progress and independent accounting

| Arm | Destination sealed | Destination verified | Publication and applied ACK observed | Native projection head/ACK/applied |
|---|---:|---:|---:|---|
| Original | 19.137 s | 35.744 s | 48.825 s | 14417/14416/14416 |
| Profiled | 17.617 s | 32.713 s | 45.800 s | 14427/14427/14427 |

Upper bounds from native process launch, max gaps 0.507/0.504 s, zero busy samples. First freshness observation and final destination verifier fell in the same sample in each arm. Publication and applied ACK also fell in the same sample, so their independent transaction timestamps are not resolved by polling. Both exact destination stages reached 80/80 verified, both 53 native freshness observations were read back, and both produce the same exact operation receipt 135/checkpoint 136, original source slots and recomputed delivery proof `04b0484cc4a4014de219d859e03882b35a1cea2a51a4730cb50cf0f553ff91a1`. Current projection for profiled cut independently verified. The control's separate pending event 14417 is one authenticated `ci_ref` insert, group digest `2a07570db88e4f8d8d34721690c36597638c0ec35be00fe4355be5c302c24b5e`. Reversing that typed suffix in memory reproduced all three canonical target tables at applied cut 14416. Adoption ACK in both cuts and current projection are different durable facts.

## Profiled owner accounting

390 extended owner calls yielded 236 admitted receipt-bearing host units. There were 154 idle owner calls, 155 stage progress units, 80 freshness units (70 ordinary and 10 resume-only), and one terminal application. Stage progress decomposed into exactly 74 frame append calls and 81 independent verifier calls. All 236 independent writer reservations maintained their original control flow. Raw trace timestamps and nested child totals reconcile exclusive wall and CPU separately. One first-line `R2> ` prefix hid 0.561277 ms CPU in a current-cut proof from the producer summary. The independent reader recovered that exact row and includes 966 proofs. Earlier reader failures (missing original tools, missing original projection connection settings, prefixed raw row) remain archived. None required replacing either actual producer arm.

| Scope | Calls | Exclusive CPU | Exclusive elapsed |
|---|---:|---:|---:|
| Native freshness observation wrapper | 53 | 584.694 ms | 714.544 ms |
| Current-cut proof | 966 | 424.696 ms | 425.830 ms |
| Finite pending discovery | 379 | 390.438 ms | 390.511 ms |
| Authenticated workspace witness | 236 | 289.408 ms | 289.767 ms |
| Writer scope outside measured children | 236 | 124.030 ms | 123.257 ms |
| Destination frame append | 74 | 32.688 ms | 32.791 ms |
| Destination independent verifier | 81 | 18.353 ms | 18.446 ms |
| Freshness epoch loads | 241 | 3.463 ms | 3.696 ms |
| Publication transaction body | 1 | 12.911 ms | 12.913 ms |
| Knowledge writer COMMIT | 236 | 37.990 ms | 184.100 ms |

The entire extended owner scope totaled 2288.938 ms thread CPU and 2566.417 ms elapsed across 42.636 s from first call to last return. The 277.479 ms inside-scope elapsed/CPU gap includes off-CPU or measurement effects; it is not a direct lock-wait measurement. Both independent writer BEGIN sites together took 4.891 ms elapsed across 236 source plus 236 knowledge reservations. Knowledge COMMIT accounts for 146.109 ms of elapsed minus CPU. Final publication-side disposition, including separate ACK, was 3.925 ms CPU/4.490 ms elapsed. Its 82 ACK-helper calls in the full profile include earlier no-result checks, so their cumulative time is not the final ACK cost. The largest measured exclusive CPU work was native observation, current-cut proofs, discovery and read witness. Bare append and independent destination verification together accounted for 51.041 ms. Owner intervals exclude inter-call host scheduling, other lanes and scheduled pauses. Neither the limited serial timing pair nor this decomposition establishes a production optimization. The 957/969 host units and 9.422/9.009 s scheduler work reflect differing actual optional work and final projection.

Local original owner fixtures additionally passed 666/666 transfer/replay units and 22/22 native-lane checks covering write refusal, independent verification, rollback, stale/unavailable observations, denied publication and denied ACK, restart/replay and two-flight fairness, in DELETE and WAL with strict ordinary GCC 15.2.0. Four fixture/driver pins matched original control and the local source copy was used only for scoped tests. These are not visits on the archived integrated cut. The local full native host instrumentation smoke compiled successfully. Original 900-second workload and G11 comparator remain authoritative, and there is no original qualification increase.

## Authentic control restart

Independent readback and genuine native restart run 53061370220/job 164306917277, overlay/reader revision `3bed68925a75e03ea45a1d0624f903bca6aace48`. The original control runtime restarted from a fresh copy of the exact stopped control archive. It used a predeclared 30 s bound or first observation of source ACK at least 14417. The stopped cut is now head/ACK/applied 14417, with all current canonical rows independently verified, exact target projection receipt and nine more integrity and FK checks. Receipt 135 and its publication, three source slots, 53-observation chain and proof were byte-identical before and after reopening. No duplicate adoption, no new model request, and no change to the input archive. Native binary `acbde9583376bdf6caaefb0be4bbb82d8f1eac6ac13b10b1d0cc7cd696e7e755`. Evidence artifact 18368159749, 4059709 bytes, SHA-256 `8fce86dc446375506f4ff943559e3ac05e711729147b8a0e3dcbdfbb5206f8db`, includes the stopped workspace and restart log. Separate normalized [restart record](restart-readback.json).

Earlier independent reader runs 53060861384/job 164305258647, 53061058456/job 164305908532, and 53061198951/job 164306368904 failed in reader setup/validation for the reasons above. Their partial artifacts 18368967445, 18370100972, 18368813042 and exact job logs remain available. Only the independent reader was retried. The native producer ran once.

## Next engineering question

No demonstrated delivery deadlock or product fix in this workload. The remaining original deferred deadline still includes the full preparation, foreground, audit, workspace sealing/verification and downstream use obligations. For the next investigation, quantify actual exclusive work in the predecision workspace audit/build/verification owner from a separately authenticated fixed predecision cut, preserving original cadence and authorship, and measure its integrated scheduling opportunities. Use the largest delivery scopes above to judge whole-original-deadline materiality if a delivery-path change is proposed. Keep the authenticated current-cut checks and independent proofs. Do not run an original acceptance matrix merely because this isolated delivery path passed.
