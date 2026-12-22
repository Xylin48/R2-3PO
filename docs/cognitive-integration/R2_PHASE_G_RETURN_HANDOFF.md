# R2-3PO Phase G — Work mode return handoff
**Replacement issued 2026-12-22.** This is the current operational handoff, not a new project or new acceptance plan. Resume directly from the exact remaining operations below. The preceding return handoff is preserved verbatim in Git at 64ade4a349d79cb6c7cece8c8189ed6479f9a98f:docs/cognitive-integration/R2_PHASE_G_RETURN_HANDOFF.md (blob 8f1461f8ec4d78d6daa9b1b142e4ad052a2d36fc). Its chronological history, cumulative handoff, permanent book, implementation log and original acceptance evidence remain authoritative for their scopes. Do not reread stale "in progress" statements as current status.

## 0. Current continuation checkpoint — 2026-12-22

Independent readback run 51089810532 authenticated the exact ordinary and leak-enabled ZIPs from run 51085023304, including ZIP integrity, the original binding fixture, changed-token/catalog/released-transaction refusal, both pinned header blobs, the exact parent-to-candidate diff and reported strict host digests. Exact raw ZIPs and receipts are in evidence/single-refresh-read-8790f7f/. Candidate 277254c2e08a27c657b24a028d36021c8256c004 remains isolated. Stopped-state readback run 51090104735 (launch e0c089b444657554d174883a98e1d39953c181c5) reads both complete ZIP/tar witnesses from original run 50964993297 against the original matrix and mixed runner. G08 remains 17/21 individual and 15/21 matched per mode, prerequisites 49/55, and formal 9/11. G11 remains open.

Start with the stopped-state readback in Section 4.3, then follow the exact original case from Section 4.4. The archive readback task in Section 3 is complete.

## 1. Repository and verified state

- Repository: Xylin48/R2-3PO.
- Active development branch: phase-g/migration-resource-evaluation-2026-12-13.
- Active branch before this handoff replacement: 64ade4a349d79cb6c7cece8c8189ed6479f9a98f. Verify the live tip and reconcile anything newer before editing. The replacement commit itself is documentation only.
- Latest promoted source: 8790f7f91cd9bec67e5f7e87846119905ad12771.
- Latest isolated source candidate: 277254c2e08a27c657b24a028d36021c8256c004 on phase-g/single-refresh-read-8790f7f. It is recoverable, NOT promoted, and its scoped fixture now passes both build modes (see first operation).
- Permanent information book exact blob: 26bf4de198326f798e39031d491e1e9ea0bde857. Preserve byte-for-byte.
- Source implementation 55/55 (100%); historical repair ledger 28/28 (100%); original acceptance prerequisites 49 executed of 55 (89.09%), five partial and one blocked; formal acceptance 9/11 (81.82%); G08 individual cases 17/21 (80.95%) and matched cases 15/21 (71.43%) PER BUILD MODE. These last two are distinct from formal gate counts. G08 and G11 open; G12 deferred. Candidate-only real-model replies already independently reviewed 140/140; paired comparison remains incomplete. No new acceptance credit has been earned by the recent experiments or terminal workloads.
- The creator's explicit priority: make a genuine completion percentage increase, even a small one. Do not substitute source edits, diagnostic counters, queued jobs, or repeated already-passing three-file cases for a completed original requirement. Do not create new denominators, loosen deadlines or discard prior failures.

## 2. Required continuity and working method

Read this handoff, R2_PHASE_G_CONTINUATION_GUIDE.md, R2_DEVELOPMENT_INFORMATION_BOOK.md, cumulative handoff.md, IMPLEMENTATION_LOG.txt, PHASE_G_ACCEPTANCE_CLOSURE.md, root error.txt, PHASE_G_STORAGE_EVALUATION.md, PHASE_G_SOURCE_OBLIGATIONS.md, and applicable original workbook volumes and implementation history. Use the guide's original paths, criteria and tooling. A previous full-read anchor is 0a0176419f9b709d631c5505a7254af2e533a2ef. At f4cb5d7b8, prior reviewed handoff/implementation/error prefixes were verified byte-identical (557/1883/2132 lines respectively); acceptance ledger first 1017 lines likewise unchanged relative to that anchor. Previous session explicitly read the error suffix 2133–2160 and implementation 1883–1930, but did not complete all remaining changed historical sections. Complete relevant required reading before production promotion. Retrieving a file is not evidence of reading every line. Do not restart completed audits or invent new source obligations. Use conversation context for working preferences, GitHub for live source and evidence.

Work in sustained blocks, continue independent operations while hosted executions run, and avoid stopping just to announce progress or a submitted job. Use exact source paths and mental execution before edits, inspect entire affected owner paths, preserve compatibility and actual native identity/receipt semantics. Original disposable native compilation/test execution is authorized. No actual physical R2 deployment, main merge, G12 integration, or acceptance criteria changes. Keep active development branch and isolated experiment branches. Preserve old evidence and failed runs. Follow error.txt rules: if a genuine new defect is discovered, record all required fields; once cause/dependents are fixed and criteria verified, delete the live entry, preserving history in logs/commits; never renumber or reuse an identifier.

Update the cumulative handoff, current return handoff, implementation log and acceptance ledger progressively as evidence is reconciled, including exact next operation, candidate, job IDs, failed cuts and actual counts. Provide the creator a compact progress panel and checklist after meaningful work; do not treat a progress panel as permission to stop. If session ends, leave an exact restart point, not a generic restart prompt.

## 3. FIRST OPERATION — independently reconcile the newest scoped regression, then work on an actual missing adoption case

Newest candidate 277254c2e08a27c657b24a028d36021c8256c004 is a direct child of 780fe385c2a23206a5143a5c8ae2280ae6de7a9d. It changes only:
- r2_ci_concept_refresh.h — af23591ac3b67f7ff895dc3007acc345ae8ae10b.
- tests/r2_ci_single_file_selection_experiment.h — 5c6c7b0e335529e2ca246792ffe2d2756d88a939.

The new placement-specific completed refresh owner uses one freshly authenticated read snapshot, avoids repeating the complete selection predicate inside that immutable snapshot, keeps registry/source inventory and revision checks, validates transaction state, change count and schema version, and retains native revision refresh outside the transaction. Generic refresh callers use the original default finish predicate. This is a local scoped witness, not a cross-transaction cache. The last source review read r2_ci_concept_refresh.h (entry/finish/payload), r2_ci_concept_sources.h and r2_ci_concept_review.h, and identified earlier repeated registry/revision authentication as further candidates only, not verified defects or authorized shortcuts. Trace r2_ci_registry.h and r2_ci_revision.h (probe/refresh owners and callbacks), and r2_ci_prepared_role.h physical catalog hashing if earlier costs remain; never carry a proof across native callback, ownership or transaction boundary.

Regression workflow .github/workflows/r2-phase-g-single-refresh-read-regression.yml on phase-g/acceptance-8719, launch b3179cb76d493aca8254cc3632f5c39e20db1d13, actual run 51085023304. Both jobs completed SUCCESS as verified at handoff:
| Mode | Job | Artifact | Bytes | SHA-256 |
|---|---|---|---:|---|
| ordinary | 157739837951 | 17557384671 | 2982929 | 4304a821dab5882d1740c093344282261d9f0f3e2de72b1468cb6e141494a7c4 |
| leak-enabled | 157739838380 | 17558716126 | 5303763 | d240fc325661f3c4dc31a34589aa20d64e00c8d366993bf95764bd78b5e733de |

Actual logs show original cognitive_single_file_binding_runtime 1/1 execution, changed-token/catalog/released-transaction refusal probe passed and strict original host compiled. Strict binary digests ordinary 7b1d83b4f3a5436ab9eebaa4629a174fa56ae5c049fb6fb99f6565718c70731c; sanitizer job host 9cfae8978ca46a33f616522e2c32f25ddeae2f0b06759afb2543996021079485. Independent archive readback and active-branch retention NOT yet done. First authenticate exact ZIP size/digest/integrity; use the existing independent readback workflow for single-selection-prefix as template, pin both header blobs above, confirm original fixture log, refusal checks, source diff and host digests, and retain exact raw archives under evidence/single-refresh-read-8790f7f. No G08 credit for this scoped fixture.

Then prioritize one missing original G08 case using a verified applicable candidate. The ordinary one-file full-review is the obvious narrow starting candidate because the promoted older revision reached 53 assessments/27 syntheses before adoption and newer experiments have not closed it. Do not blindly repeat the same failed workload on an unchanged revision. First reconcile the stopped states in section 4, identify the earliest expensive/blocked owner in that actual source revision, and choose a fix with measured effect. Compare original foreground timing, recurrent visits and actual SQLite costs against prior archived samples. Test a meaningful source correction, then original full-review endpoint, not just a new microfixture. Latest 277254c has not yet run the original workload. Use the complete tar witness packaging from run 50964993297, not the older direct ZIP path. Reuse known unchanged verified regression evidence and keep the latest complete source candidate independently verifiable.

## 4. Original workloads — all terminal, no qualifying new case

All jobs in runs 50957588098, 50963074168 and 50964993297 were checked again at handoff. ALL have terminal failure conclusions, none pending. Do not keep polling as if they are running. Do not count job-level failure or success alone as proof of individual native outcomes.

### 4.1 Earlier predecision candidate 807508a574834dde267ed849d8d1ddb7fc6fc1ad

Run 50957588098 (launch 02aa141ffd3d40fd622437a32c6e4b4d5efdbc0f).
| Case | Job | Artifact | Bytes | SHA-256 |
|---|---|---|---:|---|
| ordinary full | 157311973872 | 17507538416 | 10382076 | 1243570f61ebe8c63b3c31868ae6ebb7f7ae24350b6f9642de978f8cd5b9af70 |
| sanitizer full | 157311973535 | 17506284939 | 16293929 | bad65c31c0a177af887ba423b0f97b0429f7bad0feb076f21a4c103ffafed9bf |
| ordinary deferred | 157311973858 | 17507693007 | 11091422 | 8ba6c1a4c26bd8d07e9b967ddfa8eedc6aeb9974bc5d83c3bdf3fbdd762d4fa4 |
| sanitizer deferred | 157311974000 | 17509562912 | 16161160 | a4efa83a993af5222696704ab825c8fc9f0d2b9040266fffedbf3b9510189c94 |
| candidate-only V40 | 157311973990 | 17506545272 | 1105246 | 40430f6bdeb85adfc0eab613bb17437bb81f84e15bf73a296370c47d12ad9ce6 |

Full archives retained on active branch in evidence/continuation-50957588098/full-ordinary-readback and full-san-readback; independent readback runs 50964579700 and 50964710798. Both actual stopped split stores verified integrity/counts and exact four-file canonical projection rows. Ordinary four-file 53 assessments/15 synthesis and one-file 53/27; no adoption decision/result. Sanitizer four-file 36 assessments, one-file 37, both 0 synthesis and no decision/result. Four-file current head/ACK/applied 18764 ordinary and 10084 sanitizer. Three-file actual stopped DBs show 53 assessments/27 synthesis/decision applied/53 delivery sources/one result, but full independent original verification of these artifacts reported FileNotFoundError because direct upload omitted sealed hidden witnesses. Preserve this limitation: the readback workflow's success is not a passing complete independent native verification. Three-file already has previous qualifying credit; do not add again.

Both deferred archives remain to be authenticated, independently read and retained. Use original matrix native/transcript verifiers, not an ad hoc assertion of success. The candidate-only V40 archive is retained in evidence/same-snapshot-cut-8790f7f/raw/failed-v40-predecision.zip; exact readback.json preserves console evidence only. Reported historical ACK 1205/288/282 of 4096 in three/four/one, all enabled live drain incomplete, four-file head 2607 ACK/applied 2606. Upload omitted actual native trial directories; do not infer independently verified native state. Future V40 packaging must capture actual trial directories including hidden files.

### 4.2 Combined scoped-owner candidate 7347d94f7e0479d9088da3f92a319c253679a5a9

Run 50963074168 (launch 0f1640a171a5f9cf246fbeeabb97f5e3be1c57a4). Each job executes original per-layout prepare_common/run_trial and existing verification, not a matched cross-layout comparison. All eight original individual jobs failed; exact artifact retention and stopped DB independent readbacks remain outstanding. Direct ZIP uploads may omit hidden witnesses, so do not claim complete original verification if files are absent.

| Scenario/layout/mode | Job | Artifact | Bytes | SHA-256 |
|---|---|---|---:|---|
| full/four/ordinary | 157329987541 | 17508093602 | 5753012 | 5fa5393654a01aba3e73c4a733df925ed04137964593c1f15bdab4c3a6f2a0e6 |
| full/four/san | 157329987571 | 17508167101 | 8394758 | fc06864e916c4ba3e5aaf95b181e5a8859ef770808b5492aac0e69f958d8643b |
| full/one/ordinary | 157329987634 | 17508367930 | 3529727 | 9a8885a22ff04fd11f99000af0cd748e172bfccdaab72e538c0bd497fb9da231 |
| full/one/san | 157329987578 | 17508271734 | 7352884 | eacad525c26c9bb2cc6b4b0baedc60d8819d1f9799b67563bfac8afe54849fea |
| deferred/four/ordinary | 157329987711 | 17507788535 | 6267241 | 8015e550ede9b94d585ae1d503c340abe2a40cb3bf301997abf71c0b51535be1 |
| deferred/four/san | 157329987743 | 17508681707 | 9261421 | 8a2c69d10a4d543d9b38e0c36c1aaa3be86fec6ac49064b111f770afb41b5f7f |
| deferred/one/ordinary | 157329987184 | 17508601763 | 3561947 | dd6980fcbb12b26ce667aa2b84f6d9e808e285e9d83cd22f4c88cb471c34abe9 |
| deferred/one/san | 157329987648 | 17509665386 | 7394396 | 1058b0702bbb2f19ac32328da639db52094754bafd3f7d0e6a7fb4cdc056b13a |

### 4.3 Newer single selection/save candidate 780fe385c2a23206a5143a5c8ae2280ae6de7a9d

Run 50964993297 launch d3ffae3d85391226ef0d718c5f76ea2633c2eb45; complete tar.xz inside exact ZIP preserves hidden witnesses. Original ordinary/leak single-file full-review failed.
| Mode | Job | Artifact | Bytes | SHA-256 |
|---|---|---|---:|---|
| ordinary | 157336350280 | 17507619819 | 2057350 | a3bbf5fec2081bd815202096d11d9ce57151ba4c29f0610ca8e6e44d3221d7b7 |
| sanitizer | 157336349837 | 17509850033 | 4454874 | 81bcf787e417dc7d1e397b5ee15fc37f6b7a05197b1b6238d742fa4ed097918b |

Job log tracebacks were independently inspected: both missed original completion at tests/r2_cognitive_mixed_extended.py line 757, await_condition (exit=None). No actual adoption completion; the last logged checkpoints in the displayed failure tail include ordinary 42 and sanitizer 15, NOT final database counts. Read the actual stopped SQLite stores in these complete archives first, compare full log timelines and final durable progress, and retain independent receipts before deciding whether the next bottleneck is semantic reasoning, queue drain, audit, or publication. Local downloaded files from the prior session are not guaranteed to be mounted in Work mode. Download by exact artifact ID and verify bytes again. Do not infer a deadlock merely from timeout.

### 4.4 Exact original acceptance endpoint

Pinned original tests/r2_cognitive_mixed_adoption_matrix.py blob 80e167ec098922da961f49fb27212f8691390e6c. Same initialized common corpus, 4096 historical experiences, 32 turns, .5-second writer interval, 900-second original wait. Original mixed_run phase-1 completion predicate requires adoption_state == expected applied state AND no appended or foreground backlog. Then original code verifies full 53-root assessment and 27 synthesis, actual evidence/result provenance, restart cut (deferred), real contradictory experience, foreground result consumption and disputed follow-up. A stopped DB with current projection or complete assessments is not enough. Deferred needs first pass 52 assessments/one deferral, durable restart exact identity and fresh 53-root reconsideration. Keep original common seed, model controls and layout-specific semantic equivalence. Independent individual cases may increase original individual count only; matched cases require original matched common-corpus comparisons and attribution across three layouts. Never claim matched credit from independent seeded jobs or combine unlike revisions/builds without original authorized equivalence.

## 5. Verified prior scoped work — reuse rather than restart

- Promoted 8790f7f original full/deferred failures and stopped-cut continuation remain historical evidence in prior handoff. Diagnostic 180s continuation run 50953959005 showed ordinary one-file complete audit, manifest 80 frames, adoption decision pending, no delivered result; four-file completed 53/27 and partial synthesis audit. Independent readback 50954999669 and evidence/post-synthesis-8790f7f retained. This is explicitly outside original deadline, not acceptance.
- 807508a predecision candidate combines four-file immutable read-cut witness and single-file owned initial read prefix. Four-file 494/494 original fixture checks each mode, catalog scans 14->3 per audit/staging, 24->3 on completed offer; single-file 247 same owner statuses, catalog scans 2359->1458. Independent evidence in predecision-proof-8790f7f and single-predecision-proof-8790f7f. Not full-workload pass.
- a5737d04e69c961938a8f0f869ef7fc599c07e69 single-file queue/delivery scoped prefix; run 50958677373 both modes pass and changed-token/catalog/refusal probe; independent 50959404561. Retained evidence/single-owned-prefix-8790f7f.
- 14878dd445d91a4db4cda3a51ba4f1e1b0738016 prepared same-snapshot cut; final corrected run 50961195680 seven original owner fixtures per mode plus strict host; independent 50961877587. Prior launch errors retained; do not repeat them. Retained evidence/same-snapshot-cut-8790f7f. Separate GNU-only fixtures from those defining _GNU_SOURCE themselves, create both output directories.
- 575658a50a0041b39c5250505bdd21bccc5d214e prepared reasoning save/gap scoped immutable owner; 50961547245 both modes 2/2 original fixture jobs and strict prepared build; independent 50963547130, retained evidence/reasoning-owned-read-8790f7f.
- 7347d94 combined exact ten owner headers, then 780fe385 selection/write prefix child (header blobs c97be5d99af0c4bc74e655db4abc5b390e7e35ad and fd8e407ba4c94ff197f5013a2fed41d7880c1d4f), original owner fixture run 50963969265 both builds passed; independent readback 50964658784 and retained evidence/single-selection-prefix-8790f7f. Complete source revision includes the earlier combined changes. Neither revision passed missing original individual workload. Latest child 277254c described in section 3.
- Profiles established that full physical catalog queries were a dominant measured SQLite VM cost, but optimizing only the predecision stage failed to achieve original full-workload completion. Avoid endlessly layering unmeasured changes. In actual failed runs, trace queue progress/foreground scheduling and earlier concept review/native receipt transactions. Prove exact immutable-snapshot reuse if applicable. Keep original schema/token/role, mutation, FK, receipt, restart, selected semantic review and final verification invariants. Native callback crosses an ownership boundary: authenticate afresh. No speculative persistent cache or broad authorization bypass.

## 6. Remaining gate work and escalation

G08-A3/A4: original qualifying mixed-adoption cases and matched semantic evidence above. Finish an actual missing case, then other original cases and matched requirements. G08-A5/G11-A6: 140 candidate replies already reviewed, missing genuinely paired evidence. G11-A3/A7: original frozen historical/current V40 comparison and complete resource/variance verdict. Frozen historical baseline d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc omitted required event-29 recall in all 12 baseline trials; 16 missing-context requests and effective generation-control mismatch. Keep historical source and strict original failure. Creator has NOT approved a supplemental matched-input/effective-control comparator; earlier request for a recommendation was not approval. Do not run one as replacement or change gate. Candidate-only original V40 remains incomplete; use original tests/r2_cognitive_reproducible_workload.py and cross-revision runner/--cache-protocol paired when actually qualifying. See permanent book, continuation guide and ledger for fixed details.

Do not get trapped at G11 methodological blocker while G08 has independent executable work. No permission to extend deadline, reduce original history, lower quality checks, rewrite criteria or add arbitrary counting metrics. If one original individual case genuinely passes and is independently verified, update its existing 17/21 count in its applicable build; formal 9/11 changes only when full gate criteria met. If none passes, record actual failure honestly and continue the next independent root-cause operation rather than claim a percent increase.

## 7. Execution and artifact route

Existing disposable GitHub Actions branch phase-g/acceptance-8719; evidence readback branch phase-g/evidence-8720. Prefer Work mode's actual source checkout and native runner when accessible; previous local direct GitHub DNS/loopback restrictions existed, not inherent project failures. Exact original hosted route works. No physical host use unless creator separately authorizes. Read current branch tip before commit; use non-force compare-and-swap updates, preserve all original evidence. Use the exact existing .github/workflows/r2-phase-g-read-single-selection-prefix.yml, .github/workflows/r2-phase-g-read-50957588098-full-ordinary.yml and original read-retained.py under evidence/continuation-50893135538 as relevant readback templates. Original read-retained helper blob 0967b78d2233398dde8871db2974bde286a9e32d. Adapt extraction only for exact original packaging, retain raw bytes/digests; never modify original semantic checks to make evidence pass. ZIP safety and tar data filter, no hidden-witness omission; record actual terminal exit and original source/runner identities. For individual trial artifacts preserve entire workspace tar, original wrapper, console and exit-status. Independently inspect actual database integrity, foreign keys, native identity, assessment/synthesis/decision/delivery rows, exact projection and transcript. Missing sealed files limit credit, do not fabricate.

The Work mode session should start with section 3 and parallel exact failed-cut reconciliation in section 4, then a targeted actual qualifying case. The original operating guide still applies; the latest facts here supersede stale job status in old records. This replacement is intentionally a fresh operational handoff: no source promotion or new gate credit was made by writing it.
