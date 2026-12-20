# R2-3PO Phase G return handoff

Branch `phase-g/migration-resource-evaluation-2026-12-13`. See `handoff.md` for cumulative history.

### 2026-12-20 — E001 prepared workspace owners and span overlap source promotion
- **Exact next operation:** audit normal recurrence after these changes. Begin with `r2_ci_prepared_workspace_delivery_step` -> `r2_ci_prepared_work_page` -> `r2_ci_thread_dependents_tx` active-state join. A LIMIT on eligible dependents can still cross a growing prefix of completed or abandoned threads for the owner/key. Establish actual exact-key and owner-wide index paths and intended visit/empty/progress semantics before changing the page. Preserve frozen high water, independently committed WAITING checkpoints, replay and cursor acknowledgment. Then trace actual source append/preview/replay paths that still reach full comparisons after canonical mutation or a proof miss, and reconcile against Volumes I §11, IV §07, V §§06/09 and V40. The full starting check and documented uncertain/borrowed routes remain deliberate. Distinguish remaining source work from actual timing and native acceptance, which are the creator's.
- **Verified promotion inputs:** workspace delivery implementation `d04b97ae36f0bb83a94e44a80d0ff9505621cfb5`. Reviewed recoverable draft `7edda7e21bb3c74ae0ef122196b93ea538325910`, tree `8eac4adad71d9dbd48bb7087d4e2fbf581f9e43a`. This checkpoint is included in the new source promotion; obtain its exact live HEAD by resolving the branch. Draft ancestry was not merged. Exact changed source and fixture blobs
  - `r2_ci_prepared_reasoning_ack.h` `5a80a7e9465efaac2d6b23f3c7b992edd0476582`
  - `r2_ci_prepared_extended_transfer.h` `5eab20740803d3008b35a34ad2967c27ac769654`
  - `r2_ci_prepared_extended_lane.h` `ade56e00ae08c162354067e35ec44e0aa6de2fbd`
  - `tests/cognitive_prepared_reasoning_ack_runtime.c` `f3504db3405746cb1caefb3260a1d66d015ecdcb`
  - `tests/r2_cognitive_prepared_reasoning_ack_runtime.py` `861f0baa9fd197c86140d557f19f42d0c30c3f7b`
  - `r2_ci_prepared_candidate.h` `46fe03a4d83fb4c77d4f9b8488121b54b0fde9e0`
  - `r2_ci_prepared_reasoning_save.h` `fcc94616b97782d67cff6c079ce648c05978df64`
  - `r2_ci_prepared_reasoning_input.h` `c73911fc21d52f171acf92b7f1690a001f44bfff`
  - `r2_ci_prepared_history_scan.h` `57c21eeec6e3ba0a6d4599c29b37529382624a50`
  - `r2_ci_prepared_reasoning_work.h` `2e83f6c7aa5e73f5a61015a87e77220936308501`
  - `r2_ci_prepared_concept_selection.h` `f26cceec9c4ea30e022de3017ac8a1c01d6a3e20`
  - `r2_ci_prepared_extended_build.h` `bf651a0c9992249f31e18179f3e7e3a0d17a0664`
  - `r2_ci_prepared_cue_refresh.h` `06622ca479fb9e79a64ae02ad075e6d634ef16d0`
  - `r2_ci_prepared_reasoning_visit.h` `cb3c0813ddae35d85da0d57a50cc1c5272cb2da5`
  - `r2_ci_prepared_knowledge_lane.h` `7b3134cc0a37377b99bc1a7f454044515fe4f083`
  - `r2_ci_prepared_knowledge_delivery.h` `4e62394e0574311a514aef73ae90a22e8c324a63`
  - `r2_ci_prepared_classification.h` `e0683c73f7c892b310b71d61b308262b9f1e9f5a`
  - `r2_ci_prepared_group.h` `6c24549a3e3efccaef38f8e88052b261685f9689`
  - `tests/cognitive_prepared_group_runtime.c` `02900a281dede893c644ff09fc32eac034c1424a`
  - `tests/r2_cognitive_prepared_group_runtime.py` `ee8448ff6c9deb10a39ceae1de242c67aee90870`
- **Verified source behavior:** Promote exact source and fixture blobs from 7edda7e21bb3c74ae0ef122196b93ea538325910 (tree 8eac4adad71d9dbd48bb7087d4e2fbf581f9e43a) against d04b97ae36f0bb83a94e44a80d0ff9505621cfb5. Reasoning ACK, bounded concept selection and extended build now carry the clean transaction-owned workspace witness across their guarded write and clean release. Their guards exclude thread DML. The dedicated reasoning owner consumes the exact saved-thread result for candidate creation and reasoning checkpoint save; the gap and historical scan guards cannot write threads. A generic reasoning callback keeps complete independent validation. Remove a redundant final FK scan only where the preceding validation already proves FK integrity. Preserve exact source/knowledge cut, workspace identity, delivery cursor, receipt disposition, scoped audit-epoch bumps, rollback and commit/cleanup status. A changed work proof is not retained after unsuccessful commit, after cleanup failure, or after a no-result callback that wrote before rollback. The explicit read snapshot adapters for classification, knowledge, reasoning, cue refresh, historical planning and extended selection/copy/freshness/publication now reuse only the exact owned workspace read proof. Exact receipt, operation, frame and source identities still read inside their original snapshots. The work witness clears on uncertain release.
- **Remaining conditional investigations:** C010 fixed live camera mode still conflicts with the general Eyes native-geometry comment; prove the intended capture policy before altering V4L2. C011 Observer and Activity.txt use numeric Life Log IDs and retain per-connection/read and persistent file cursors; supported stopped versus live replacement and archive behavior still need reconciliation. C012 active prepared cue reconciliation retries absent refs; present legacy formation publication creates both refs even for a null decision, leaving pre-contract migration/restore reachability unproved. C014 current NOCASE inventory can collapse case-colliding loose files while device actions still identify an actual path; compatibility policy unresolved. C021 adapter byte budget is checked after SQLite materialization, under the owner read lock; exact native preservation and oversize semantics stand, and SQLite-owned cost remains unmeasured. No behavior changes or closures for these five.
- **Ledger:** six outstanding, 22/28 resolved (78.57%). Permanent book unchanged. No builds, fixture/database execution, CI, deployment, timing measurements or physical acceptance.
