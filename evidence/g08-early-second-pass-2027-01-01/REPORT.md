# G08 original sanitizer cut, early second-pass service and claim recovery

## Authentication and original workload

Development entered at `a419b1908ae4322ac3723968aab11b0e7013fe90` and active handoff blob `64fee92e516894ed94b55b19c55e2206e0cc9185`. Original failed leak-enabled four-file run 51177438827/job158062840540 at `94b439771af30cba91e4e0171f19ab5f5ce7a489`, ZIP 17600365410 SHA-256 `f629e62493d9c7b59518726e42e5b614b51fda5db59dcca68e45deeca3ec3dc3`, inner tar SHA-256 `e93ae27b55917ee039df6185e06bc32c32781d6f3c611f2d85e01289fde44917`. The original verifier ledger and 900-second failure carry forward.

The archived target included a 29,240-byte knowledge rollback journal, SHA-256 `d7f4a9db426fedc1a658a5a3aba681c86a805bb84735a9251160c1b58b9f53f1`.
The raw member hashes were authenticated before SQLite opened a byte-exact disposable copy. Recovery removed that copy's journal, changed its knowledge DB from `1b0e63b918ad10f18fea6be4b36c9b1e8dae238c04c6f93024e384ee5ec332ab` to `8e094b7e989435dcb26609ac5e932615be322ce45a46bc47e3587c1b3ecf1202` and redistributed transient WAL shared-memory read marks on three native databases. The original archive and untouched extraction remained byte-for-byte. The first local assertion treated transient shared-memory hashes as stable across a SQLite read; the recovered comparison now records those changes separately and still checks database, WAL, journal and complete untouched extraction hashes.

The authenticated recovered source has 4,230 native conversations, 52 first-pass and six second-pass assessments, one deferral and one original retry, checkpoint 61, no synthesis or adoption. Native projection head 7592, target applied 7590 and source ACK 7590. The only pending group covers 7591–7592, digest `3bc9fe1510f5e5c7a0ce3e59621301086d8fd4a6bf3eba0a7a68f0f842e8a186`. The independent reader reversed the typed source suffix and reproduced the target's canonical applied rows. The events are a native owner probe observation advance 3611→3612 and historical event 381's source observation 1→2 at unchanged revision 1. They do not themselves complete the consolidation job.

The exact original archive pairs its six second-pass model offers with the six durable receipts and the original native event, revision and slot. The observed interoffer intervals between those six were 23.434, 20.333, 24.743, 17.117 and 18.202 seconds. No formation request fell inside those intervals. The last interval contains one model record classified as other. At stop, feed coverage was 426/4185, with 45 pending jobs and one claimed job. The historical failure's remaining latency cannot be assigned to intervening formation requests within this sampled second pass.

## Bounded native early second-pass continuation

All arms used fresh copies of the same authenticated recovered state, the original four-file native host setup, leak-enabled ASan/UBSan, the original deferred scripted oracle, context 8192 and four-second cadence. Bounds were 120 seconds or three additional commits for second-pass roots 7–9 and acknowledgement of the original group. The original historical and later controls were preserved separately. All four runs committed receipts 61–63, binding exact original native events 25, 26 and 27, revision 1 and slot 1. Native conversations and original accepted rows were preserved.

| Native arm | First visible original group ACK | First visible 3 added assessments | Canonical stopped projection |
|---|---:|---:|---:|
| Historical original | 1.777 s | 76.354 s | 8213 |
| Later original control | 1.778 s | 66.455 s | 8207 |
| Later observed control | 1.779 s | 65.420 s | 8209 |
| Historical original observed on its separate worker | 1.518 s | 50.531 s | 8226 |

First three arms producer 53230842684/job164843303729, raw 18438032384 SHA-256 `a1b8d8d391e6c5d75e07b5207d8981b58e63a12c849b18b1612446b10a8b2a0a`; historical observed 53231157506/job164844316854, raw 18438027967 SHA-256 `470fb57bd326ded10ba43009e8d8ccad30b717cdb2b3710f5b5be6960b4db35e`. The production history, platform and chronological arm positions limit direct attribution. Same historical source differed by about 25.8 seconds between its two observed runs in separate conditions, while all four matched the actual review identities. These results do not support a cross-revision speedup claim.

The older observed host ran 107 single-source refresh advances, 55 ordinary and 52 earned, with three complete 35-source passes and two sources on the next pass before shutdown. It spent 3.317 s thread CPU within measured selection scopes. Actual scheduler sleep was 41.218 s versus 41.188 s requested. Each selected input became a reasoning request within 0.224–0.230 s of observed complete readiness. The later observed arm ran 105 advances, 54 ordinary and 51 earned, and spent 3.669 s selection CPU. Actual sleep 52.761 s versus 52.732 s requested. Complete readiness to the three reasoning calls was 0.159–0.166 s. Neither observed arm emitted a formation request. The full-trace sums include orderly shutdown. The disjoint accounting below clips each sleep interval at the third externally visible receipt.

## Scheduler pause attribution from unchanged archived traces

The existing monotonic traces allow separate windows from the first source unit to observed complete readiness, readiness to the model request, the model call, return to commit and commit to external observation. The reader verifies the exact archive hashes and reconciles all clipped wait intervals without double counting.

| Three source-refresh windows | Historical observed | Later observed |
|---|---:|---:|
| First source to complete readiness | 44.080 s | 58.553 s |
| Actual scheduler sleep inside those windows | 35.267 s | 46.839 s |
| Elapsed remainder outside observed sleep | 8.813 s | 11.714 s |
| Complete sleep intervals | 285 | 285 |
| Requested sleep range | 80–216 ms | 84–252 ms |
| Mean requested sleep | 123.649 ms | 164.253 ms |
| Total native model-call time across the three requests | 0.0040 s | 0.0046 s |

No one-second idle sleep intersects any of the six measured source-refresh windows. The three one-second pauses in each full trace fall elsewhere. Inside the refresh windows actual sleep was 4.002× and 3.999× the respective elapsed remainder. This directly locates the wait in the normal advancing-work cadence. Both exact runtime implementations retain the same rule, four times measured slice duration with an 80 ms minimum for advancing backlogged work and a separate one-second idle path. Archived runtime blobs `8eb8d7d05b128c21d380e8abfdc9b998c7d4c0e3` and `282a9717cdcd64c5e50fa6943aeea4e82e0342ca`. After clipping at the third externally visible receipt, sleep accounted for 38.424/50.531 s and 50.510/65.420 s. The elapsed remainder includes ordinary work, lock and I/O wait and scheduling outside the traced sleep. It is not exclusive CPU. The measured selection scopes account for only part of it. Equal wait counts and this conversion establish how the difference accumulated locally, without identifying which subsystem or worker condition caused the preceding slice-duration difference.

Reader run 53233246200/job 164851019528, result retained at `3c06a907d237bb1017171c06e4d32a6252f3105f`, readback blob `82636b239cf147257c35d2d62522c4410b908146`. The next native measurement should attribute exclusive time and wait for the ordinary owner lanes sharing the slices before choosing a change. Preserve legitimate visits and the original cadence.

## Actual hot-journal recovery

A separate copy of every original archived byte was given directly to the original native program. The fixture verified all clone files before launch. It did not open the live clone's knowledge database on behalf of the runtime. The runtime recovered and removed its journal and applied/acknowledged group 7591–7592, first seen jointly complete at 1.518 s. The independently reopened target contained the exact group receipt and canonical projection 7600. The original claimed consolidation job 432 for native event 381 nevertheless remained state 2 / attempt 1, with neither job publication nor job ACK. All four review arms also preserved that claim. Job publication and native projection ACK are separate events.

Producer 53230966697/job164843694952, raw 18436774776 SHA-256 `97067c1fec0c9c990334b7316cf57e9e69b581fbb50c69afa1824eb6ed4073d8`. Independent reader 53231591833/job164845715513 retained journal readback `16b3385b804b5755c5ae65588301f298f58cff2c`, matched review readback `2198209375f3c4b172c47e33c4f45c09cc2d5414` and historical clock readback `b539e80276fd0e65cea29170d3e5c361e5a2bddb`.

## Optional formation return witness

The earlier retained formation-traffic cut was reopened with one additional observation of actual formation return codes. Producer 53231554073/job164845594394, revision `8c81696c6eadce8e40fb9bd709c2d26b19dde296`, raw 18438384080 SHA-256 `dd5228808784bcb0c9387a602eb89c8f0071e9ffea294e89237e22270e606ade`. Independent readback 53231955442/job164846866269 verified the exact persisted review rows, native projection and dispatcher choice, normalized blob `bdf4d21520013269f55c4c8419909a009b3a8831`.
The run returned seven actual formation model responses and 90 prepared-no-input observations. At locally ready and model-due version 20 the preferred formation path returned dispatcher IDLE and visit 0. The same round then used original reasoning input and transport. At version 21 reasoning handled the ready and due opportunity directly. The older ready-and-due formation consume without transport did not recur under this separate trace. The extra witness identifies the actual new return code while the earlier consumed return retains its original unclassified scope.

## Distinct native claim ownership and controlled same-directory restart

The previous archived foreign claim was job 432/event 381, revision 1, state 2, attempt 1. An original native consolidation claim is tied to the locked storage directory's owner identity. The test observed the current guard's boolean return without changing the ownership rule or printing tokens. On a fresh disposable authenticated workspace the native host then committed new pending job 433/event 382 to state 2/attempt 1. A fault hook paused the child immediately after the native claim commit. The controller independently read the durable claimed queue row, then terminated only that disposable process. On a cold process restart in the same workspace path and inode, the old claim's guard returned 0 and the genuine interrupted claim's guard returned 1.

The original owner released job 433 to state 3 (deferred), with no target conversation episode or acknowledgement yet. The original foreign job remained state 2/attempt 1 and unacknowledged. In the live sample the genuine release first became visible at 6.025 s. Native current projection reached 7625. This demonstrates an authorized recovery path for a matching owner and distinct rejection of a foreign claimed attempt. It leaves ownership transfers outside the measured scope. Review and job projection acknowledgement are separate.

Producer 53231891183/job164846661513, revision `4a859c5886d437a8c3f583b088eca3b0112305eb`, raw 18439185263 SHA-256 `1351d1eba5cb9f859fd8c847b5f8644c0ecda8b5c2fa345cc3189640451c0f4c`. Independent normalized `f92fc5f3e25da90f064cedade81dd48934b53f1d`. The genuine held child was intentionally terminated after the controlled committed-claim cut and the reopened process exited 0. Correction of the original failed leak run is not implied by recovering an authorized matching claim in a new bounded scope.

A fresh copy of the stopped, independently verified deferred cut ran the ordinary, uninstrumented later control `46eae71a4760a7daeb4e247af809fb5140ec6532` without a special queue command or database write. Job 433/event 382 reached state 5 at attempt 2 with episode 433. The first external sample was 2.208613997 s from launch. The persisted event kept revision 1 and digest `e3c54aa51e1ce89d20c6a4f19c1a38eb31eda9d0c51363af99c575eb4a775bdd`. The independent reader reopened both stops, checked unchanged native corpus and job 432, verified the produced publication and acknowledgement for event 382, and verified all nine source events through canonical head/applied/ACK 7634. Job 432/event 381 remained claimed with no publication or acknowledgement. This proves actual retry of the newly released native consolidation claim at this input. The acknowledgement is the native consolidation acknowledgement for that event. Adoption qualification still requires its own delivery evidence.

Retry producer `2b36cddc5cd4ab08090467596d9e1b3b583c1c08`, run 53232335610/job 164848084681, ZIP 18437758872 SHA-256 `4c072b4238c931e88f90e38fbceeb315e290e46aa4ecb2457364496dfe2d0a6f`. Independent reader run 53233040916/job 164850322601, raw retention commit `9c9c249fd02962c97baf84aa6b9821b89b17c71e`, readback blob `6cfc3c6fc1c29440b9cf22a7423965b28abc4177`.

## Same-worker ordinary-lane attribution

The first attempt (53233712634, producer 164852561212, reader 164853534827, artifact 18439801729) was retained at `0aa37ef1d2c62e1138cdf95572397c1825061af4`. The historical fixture failed compilation because its scheduler report has no `maintenance_extra` member. Its later arm reached the requested stop, but the paired reader could not verify a missing historical result. This was a measurement-harness failure.

Revision `a2e7ed4bb71433efbfae80674c3a15b6dd697afb` records the historical field as unavailable and reads the actual flag in the later fixture. Run 53264070967 used one worker with historical first, a fresh authenticated clone per arm, original four-second model interval and leak-enabled ASan/UBSan. Each build issued three reasoning requests and reached the three-assessment stop with exit zero. The separate reader independently matched receipts 61–63 to native events 25–27 at revision and slot 1, preserved all 4,230 native conversations, and verified the original target receipt, ACK and stopped canonical projections. The original group ACK was visible at 1.780/1.781 seconds. The third assessment was visible at 79.714/75.464 seconds, with canonical stopped cuts 8213/8209. One fixed-order comparison controls placement within its pair but cannot establish a revision speedup or original 900-second qualification.

| Three source-refresh windows | Historical | Later |
|---|---:|---:|
| First source through complete readiness | 70.955 s | 68.098 s |
| Measured scheduler sleep in window | 56.753 s | 54.180 s |
| Time outside both traced units and sleep | 0.745 s | 1.099 s |
| Fully enclosed scheduler units | 654 | 641 |

| Dispatch grouped by returned lane | Historical count / wall s / CPU s | Later count / wall s / CPU s |
|---|---:|---:|
| selected source | 102 / 5.332 / 5.011 | 102 / 4.513 / 4.081 |
| intent | 115 / 2.213 / 2.039 | 102 / 2.119 / 1.719 |
| recent | 51 / 1.598 / 1.428 | 51 / 1.956 / 1.423 |
| historical source | 51 / 1.856 / 1.610 | 51 / 1.892 / 1.603 |
| maintenance | 51 / 1.491 / 1.239 | 51 / 1.335 / 1.128 |
| projection | 29 / 0.141 / 0.116 | 29 / 0.140 / 0.110 |

Returned-lane labels include preliminary guard and idle probes that occur inside dispatch. They do not apportion exclusive time among every internal owner. Inline evidence delivery can occur inside selected-source refresh, while a projection-only dispatch is independently classified. The nested selected-source scope covered 105 calls in each arm, totaling 5.409/4.569 seconds wall and 5.078/4.128 seconds thread CPU, across all three refreshes. In the later arm, the 210 selection checks used 1.901 seconds elapsed and the 105 concept steps used 2.667 seconds elapsed. Observing the source includes separate source commit (1.005 s), target publication (0.827 s), ACK (0.333 s), and exact post-delivery confirmation (0.101 s). Those scopes are contained in the selection path and must not be added to its elapsed total.

Producer 164949416801, independent reader 164951033175, ZIP 18452256197 SHA-256 `8a002aa56a2f21398c11e54d17b43c26e8c09ad0812c195f9a93d92bb0b726b2`, durable archival commit `9ba6a64aae36977b810223c73eaf3771e9f73af0`, readback `1c94c1b258f247b67373fec9fa20e4c500b7e175`.

## Native selection validation by operation

The first route, run 53264886626/job 164951980236, stopped before compilation because the producer reader directory and artifact upload path did not match the new fixture root. Logs and the failed revision `923e42ecc673d79207468225ff950e19147a90d9` remain available. Corrected harness revision `75a59f096ba91d07ca59f6e4686c1d367c0515f0` reran only the later original source on a fresh authenticated clone with the same bounded scope. Producer 164952397552 and independent reader 164953285780 of run 53265022561 completed. Exact ZIP 18452117802 SHA-256 `33e5bc9150e6d722ed091cddefaa20aed37decdbaf718c68d494dd748dc0229c`. Durable commit `65cd94d9ebc3dd8865aaa76eb2d31a6190276782`, independent readback `f36053bf459fad175f301401c79cdde9cabb4665`.

The independently reopened state preserved the corpus, confirmed exact receipts 61–63, and verified the original pending group was acknowledged by the 1.778-second sample. The third assessment was visible at 71.400 seconds and the stopped head/applied/ACK was 8209 with exact canonical rows. There were three actual reasoning requests. The diagnostic did not run through synthesis, adoption or downstream delivery.

| Validation scope | Calls | Wall s | Thread CPU s |
|---|---:|---:|---:|
| Before native observation | 105 | 0.856 | 0.856 |
| After observation, ordinary | 102 | 0.844 | 0.844 |
| After observation, final source | 3 | 0.030 | 0.030 |
| Workspace binding | 210 | 0.106 | 0.106 |
| Selection snapshot | 210 | 1.448 | 1.447 |
| Concept review | 210 | 0.749 | 0.749 |
| Extended attention | 210 | 0.503 | 0.503 |
| Root current | 420 | 0.013 | 0.013 |
| Root resume | 210 | 0.004 | 0.004 |
| Rank read | 210 | 0.003 | 0.003 |

Concept review and extended attention together occupied 1.252 s of the 1.731 s spent in guard checks for the 105 selected-source visits. The nested workspace binding and snapshot figures are parts of the before/after totals; review, attention, root and rank scopes are inside the snapshot. There was no gap replay in this archived cut. Root-current checks and saved-root resume totaled approximately 17 ms, so this sample gives little reason to tune those cursor reads.

The exact later source paths are `r2_ci_prepared_concept_selection.h` lines 163–237 and 255–312, and `r2_ci_prepared_read.h`'s classified reserved read. The first guard validates the thread, review, extended attention and saved proof before the native read. Native observation separately commits a source group, publishes that group to the target, independently ACKs it, rechecks the result and may enqueue feedback before the second guard. The native operation therefore crosses the original source and target snapshot boundaries. Review input uses exact observed statuses, revisions, provenance, classifications and scope. Extended attention validates current progress and the next inventory root. Near-equal guard times alone supply no authority to reuse a released proof. A later material improvement must preserve both current cuts and first check whether this distribution and its effect on the original deadline persist into deeper second-pass work.

## Qualification discipline

Original 900-second predicate, original scheduler cadence, finite-round fairness, native proof ownership and frozen G11 comparator remain authoritative. Source 55/55, historical repairs 28/28, individual 41/42, matched 39/42, formal 9/11, prerequisites 49 executed, five partial and one blocked. G08-A3/A4/A5 and G11-A3/A6/A7 remain open. G12 remains deferred.
