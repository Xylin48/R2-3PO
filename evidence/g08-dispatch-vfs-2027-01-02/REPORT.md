# G08 original all-role dispatch VFS — terminal 2027-01-02

Entry dev 047cbe080f20357a425952cf6cbb7b1205635ada, handoff 35f215cf04f3b6026eb71f2513de4db416f5f189. Original source 46eae71a4760a7daeb4e247af809fb5140ec6532, scheduler 73d276b52fa0f67b95545457ebc65bd829182c1d. Source phase terminal evidence 647e3612045fe39980b05f005cbd358453da5cd1. Reuse authenticated donor 18099864416, [52,46], checkpoint 101, projection 9646, exact original 120-second diagnostic bound and 4-second model cadence, original 900-second qualification unchanged. No product source, original scheduler policy, journal/sync/lock policy, proof, or ownership change.

Producer launch 85ccaeaa6c0880e5efc5e63d232a7a14f82831c3, run 53278642364 job 164996009498; separate reader 164996871417 both terminal success. Artifact 18457582691 (5,859,051 bytes), SHA256 06b5858ef18bee58a717916e3cd60d03977674ecba0c3d192fe5585ffaa73866; verified ZIP CRC and executable SHA256 15122625f08a5cfab6639b95b8b56a20bf542dda1744d7638ccfa6cb8dc30f13. Retained at b10270c60aeb873515c2382f9d20537ebc5b1642 directory dispatch-vfs-53278642364-1: raw ZIP, artifact metadata, reader logs, dispatch-vfs-readback.json blob 6d6a01d46b0c8c26cae7892fe0670d212868b6ec and ordinary-lane-readback.json blob 11717459648d152f17da1c2e7824b16e032b956c. Independent native receipt verifier exact receipts (101,47,65,1,1), (102,48,66,1,1), (103,49,67,1,1); [52,49], checkpoint104, head/applied/ACK10266, digest 62255d75276d4231e1ab0f42313603da0cc3451c22dad9b51d7350f614c8a0e1, unchanged native corpus, three reasoning requests, no formation. Third receipt first visible 46.518186199 s. Actual native exit0, no sanitizer diagnosis. All nine integrity/FK pairs rechecked locally on disposable extracted copy. Five native stores retain WAL, all four derived stores DELETE. No qualification credit.

90,893 forwarded VFS operations, zero buffer overflow; 756 roots, 676 dispatches. Every operation mapped to an actual serialized dispatch and contained by its wall/thread CPU clocks; disjoint operation intervals. No observed operation longer than 50 ms (maximum xSync 1.059725 ms). The measured role costs (elapsed minus thread CPU, ms):

| Role | All operations | Sync calls | All off-CPU ms | Sync off-CPU ms |
|---|---:|---:|---:|---:|
| Episodic | 45247 | 2064 | 290.586 | 278.798 |
| Knowledge | 34188 | 918 | 133.946 | 124.312 |
| Queue | 7078 | 468 | 56.694 | 54.769 |
| Workspace | 3066 | 171 | 25.165 | 24.237 |
| Native | 1314 | 0 | .453 | 0 |
| All | 90893 | 3621 | 506.844 | 482.116 |

Measured sync off-CPU fraction 95.12% within forwarded operations, NOT entire workload or historical tail. Trace starts/ends at dispatch, excludes optional work outside dispatch; 370 source commits, 272 publication commits and 318 independent source ACK commits scoped in dispatch. No claim that those counts are all durable canonical groups. Earlier direct VFS run 52706164352 proved historical source commit tails dominated by sync on its particular worker; this fast run did not reproduce them. Neither result identifies all kernel/scheduler delays. Native elapsed values across workers are not controlled comparisons.

## Independent journal lifecycle check and actual canonical suffix

read_journal_lifecycles.py at 94de358049e55beb59899789f7cc112ef1fe192f and independent local replay of raw TSV verified 1525 complete rollback journal open/close/delete lifecycles; zero unfinished lifecycles. 1207 xRead returns SQLITE_IOERR_SHORT_READ (522), each expected eight-byte journal-tail read in a complete three-sync cycle, not a native failure. Every other forwarded return 0. The 1207 synchronized cycles each have two journal and one main-file sync with original flags 2; the other 318 are knowledge preview journals, all no-sync and contained by their source writer; each delete occurs in its actual source_target_release rollback scope. No sync paid by those previews. The 960 scoped commit cycles are 370 source, 272 publication, 318 ACK. Remaining 247 synchronized cycles are 156 queue, 57 workspace and 34 knowledge: 104 queue and 52 workspace in recurrent maintenance, 52 queue in historical-source, 17 knowledge each in intent 17 and 18, three workspace in intent 15, two workspace in recurrent concept. These are observed dispatch role/operation counts, not a complete catalogue of optional model transactions.

SQLite canonical suffix independent local readback, exact 336 contiguous new groups from 9647 through 10266 and 620 events, with actual before and after images:
- 232 groups have two UPDATE events, owner observation plus existing revision observation increment by one, no content digest, revision, status, generation, or known-state change.
- 52 groups have owner observation increment and new revision INSERT.
- 52 groups have one new canonical reference INSERT.
All 284 owner UPDATE events change only the observation column, each exactly +1. All 232 existing revision UPDATE events likewise change only its observation, each +1. The image types and event sequence verified, original current rows and ACK independently verified above. These 232 groups are not no-ops. Registry prepare and apply at original r2_ci_registry.h 0a2e2928f7baf1623617baf1d84fbc848625299f lines 117–149 require next observation=prior+1 and compare the exact old generation/status/counter. Revision prepare/apply r2_ci_revision.h 309504ca161040e9d3527f5e885df022f543124d lines 217–263 increments the observation independently of content revision and performs exact prior CAS. The saved/current lineage predicate at 325–332 and registry dependency at 217–219 use those distinct observation counts. Removing unchanged-content writes would violate the current freshness/receipt semantics. No such optimization authorized. Do not reuse a proof across a fresh native observation or combine independent source/target/ACK commits.

Next useful question is controlled same-worker storage placement sensitivity of the original full synchronous, same-binary integrated diagnostic, not another cross-worker timing comparison, weakening durability or changing journal mode. Use a disposable volatile-memory control only as a nonqualification contrast against the worker's regular filesystem, preserve actual owner and model semantics and original source. If it materially affects elapsed service and slice amplification, quantify; if not, preserve negative materiality. A volatile copy cannot qualify original durability. No topology selection, production changes, physical robot, real model or main merge authorized. G08/G11 accounting unchanged.

## Materiality follow-up: original failure versus short diagnostics

Original authenticated raw artifact 18099864416, exact original source and archive SHA pins above. Re-examined all three stopped deferred-review model transcripts. All actual concept-reasoning requests on each layout used llama3.1:8b, context8192, num_predict512, think=false and identical remaining effective options (min_p0, batch128, presence1.5, repeat1.0, temperature.7, top_k20, top_p.8). This is scripted original workload, not G11 real-model replay. Times below are actual request clocks, not independent durable commit timestamps or a reconstruction of the precise await start.

| Layout | Last foreground request to first restart reasoning (s) | Restart pass1 requests / span (s) | Pass2 root requests / span (s) | Synthesis requests / span (s) | Last reasoning minus last foreground (s) |
|---|---:|---:|---:|---:|---:|
| One-file | 37.481 | 37 / 344.038 | 53 / 368.974 | 21 / 135.401 | 897.727 |
| Three-file | 6.407 | 37 / 307.416 | 53 / 394.775 | 26 / 168.194 | 895.743 |
| Four-file | 33.555 | 37 / 411.737 | 46 / 436.788 | 0 / none | 890.600 |

Root-only pass2 median intervals one/three/four 6.894/7.172/9.086 s; synthesis median one/three 6.510/5.692 s. All three original layouts remain failed in this matched deferred archive; four-file has seven roots and all 27 synthesis pages still unearned, followed by original verification/adoption/delivery. The four-file's own second-pass median cannot be substituted for unmeasured future synthesis, nor may the time from final foreground request be declared the actual await-start timestamp. The original one/three failures demonstrate the original deferred service-capacity question is not isolated to a single four-file storage path.

Replayed all matched ordinary slices from 18452117802, 18455559978, 18457816103 and 18457582691. Every requested pause below 1000 ms exactly equals max(80,4*recorded work_ms) from original scheduler runtime blob 282a9717cdcd64c5e50fa6943aeea4e82e0342ca lines1075–1093. Every 1000-ms cap in these matched slices follows elapsed>=250ms; no cap with lower elapsed. Prompt-prefixed initial wait separate.

| Diagnostic | Slices | Work ms | Requested wait ms | 80-ms floor | 1000-ms cap |
|---|---:|---:|---:|---:|---:|
| Earlier early-cut | 307 | 14753 | 56304 | 1 | 5 |
| Earlier slow later-cut | 286 | 25290 | 92012 | 1 | 15 |
| Source-phase fast later-cut | 268 | 9139 | 36336 | 7 | 3 |
| All-role fast later-cut | 267 | 9199 | 36536 | 5 | 3 |

In the all-role fast trace 265 matched slices include sync operations. Removing only the recorded 482.116331 ms sync elapsed-minus-thread-CPU, as a **fixed-trajectory arithmetic sensitivity** while holding all other work, flags and slice boundaries fixed, gives 1424–2432 ms of possible requested-pause reduction (integer-ms rounding envelope and optimistic cap transition). Five affected slices already at floor. Even the optimistic work-plus-pause reduction is 2914.116331 ms over the 46.518 s three-receipt diagnostic. This is not an actual timing measurement, predicted result or authorization to skip synchronization: changes in elapsed slice time can alter real scheduling, work counts and model readiness. The historical slow tail could behave differently; no extrapolation to 900 s.

Re-walked all 159,661 whole-host raw records in 18296246872 (SHA pinned), disjoint exclusive thread CPU by dispatch, not just first-to-last contained interval. All dispatch CPU P1/P2 12.532317429/12.482819027 s; nonselection 7.082441584/7.193167059 s. Exclusive catalog CPU 4.81510/4.78719 s, role excluding nested catalog 1.24390/1.25823 s. Outside selected-source lane catalog3.34402/3.38747 s and role.84589/.86816 s, combined ~59.16%/59.16% of nonselection CPU. Nonselection largest lane CPU maintenance1.79863/1.82361s, historical source1.60595/1.61412s, recent1.48527/1.50802s, intent1.01568/1.03357s. Largest catalog path open_owned/phase_hit/role_pair/role/catalog 1.25316/1.27632 s inclusive of all dispatches. This is not proof those checks can be omitted; the prior narrow catalogue reuse, broader unsafe witness, merged SQL and digest batching negative results remain terminal. No new role/caching change justified by rediscovering a measured cost. The reproducible independent read-only chronology/slice/CPU analysis is retained at 4cb07ef992c14cf05fd576b9c02186d38d0f022a. 
