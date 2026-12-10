# R2-3PO — Work mode engineering handoff

**Date:** 10 December 2026  
**Status:** Active development, not a release authorization  
**Repository:** `Xylin48/R2-3PO`  
**Continue on:** `audit/foreground-action-context-2026-12-04`  
**Last executable checkpoint:** `3ce6497111e02af4854cb621ab97e469522b90a7` (the commit includes its implementation log). Subsequent handoff commits are documentation only. Verify the actual branch HEAD before changing anything.

## 1. Assignment and authority

This is a temporary transfer of the ongoing R2 cognitive integration work to Work mode at the creator's request. Continue the existing implementation, not a replacement architecture, and leave a complete written return handoff for the original development conversation. The creator intends to return to that conversation to finish the project. Do substantial coherent workloads, not a one-bug-per-turn ritual. Work within the authorized repository and test environment. Do not merge, deploy, reset the robot, or start the next project on your own.

The current engineering milestone is **Phase F: recurrent coordination and inference integration (Volume III §08), specifically Volume IV §§10–11: concept development and recurrent flow**, with testing under Volume III §§10–11. Previous shorthand “Phase F sections 10–11” refers principally to Volume IV. We have not completed Phase F or Phase G. The next executable work is explicit gap traversal and reassessment for extended historical semantic review, followed by whole-chain validation, transferable adoption provenance, and revision-aware delivery. See the companion Volume V for detailed proposed contracts and acceptance cases.

The creator's goal is that R2's memory and thought processes operate as a recurrent, interconnected system rather than one-way retrieval followed by a disposable answer. R2 should be able to form, reconsider, suspend and later resume a thought from genuine recorded experiences. His conclusions should develop from evidence, not be prewritten into a prompt. This is an engineering goal, not a claim of biological consciousness. The system supplies capabilities and relevant information; R2's model can decline an interpretation or remain uncertain. Do not force every thought through every layer.

### Non-negotiable scope and compatibility

- Follow the Nintendo analogy in Volume IV §02: add the new capabilities while retaining native interfaces, persisted data, behavior and old formats. Keep supported legacy installations usable. Additive schemas and explicit compatibility checks, not mass rewrites or wiping databases.
- Existing Life Log, Memory, Diary, Reality, Visual, Sensory Journal, Reward, Addiction, Ears, Eyes, Watch, Shell, television, and other native owners keep their responsibilities. Existing accepted events and user text remain exact. Do not create an independent new “experience” when a record is recalled, mirrored, summarized or imagined.
- Preserve the original startup identity prompt, learned identity/history, text model Llama 3.1:8B and visual Qwen-VL 4B split, and the existing model routing. Do not seed a fabricated biography or hardcode preferences, knowledge about the creator, answers about past activities, or an expected learning result. Read exact model tags from the branch and installation configuration rather than renaming them based on this document.
- Preserve immediate consecutive-message context, actual diary and conversation persistence, the original native foreground response path, audio/video owner boundaries, ordinary shutdown, cancellation, authorized actions, and user control. Repair the cause of a failure rather than hiding it with canned responses, silent truncation, indiscriminate retries or manufactured success. Do not remove correctness checks, transaction invariants, authorization boundaries or other essential protections in the name of eliminating workarounds.
- Do not add Living Colors world/house, avatar, phone, store or virtual environment integration. Its three original workbook texts are historical research inputs; their neurological ideas were already adapted to this standalone R2 workbook. The Alternate Self Lab database/integration project is **deferred until this overhaul is complete and the creator authorizes that next project**.
- Do not add another physical database or independent inference worker merely to match a diagram. Current logical roles live in three derived stores (workspace, queue, index), alongside unchanged native owners. Physical storage experiments are Phase G work, not a prerequisite to fixing a logic bug.
- No real robot, physical device, camera, microphone, television, or deployment-host tests in this temporary handoff unless the creator expressly authorizes them. Use isolated offline synthetic records and copied fixtures, with actual native adapter implementations where possible. Do not use live personal databases as scratch data.
- Preserve unrelated branch work, including holiday shell changes. No force push, destructive cleanup, branch switch, main merge, automatic PR merge, or history rewrite. Do not treat CI, a pull request, or a green compile as proof of functionality.

## 2. Read the books — how to use them, not just where they are

All paths in this section are relative to `docs/cognitive-integration/`. Read the full texts, including diagrams, acceptance cases and decision records, in order. The titles below are actual filenames on the handoff branch. Chapter numbers are the reliable anchors; line ranges refer to the executable checkpoint and can move with append-only revisions.

| Document | Why it exists | Most relevant anchors |
|---|---|---|
| `READ_FIRST.txt` | Workbook orientation, continuity rules, design-vs-evidence distinction | Read in full; original baseline is historical, not a reset target |
| `R2_COGNITIVE_INTEGRATION_VOLUME_I.txt` | Neuroscience/comparative rationale and limitations; bridge from Living Colors research | §§03–05 working memory/encoding/stabilization; §§08–11 source monitoring/revision/relations/coordination; §§12–14 actual baseline and references |
| `R2_COGNITIVE_INTEGRATION_VOLUME_II.txt` | Functional contract and engineering design | §§02–08 identity, four roles and adapters; §§10–13 learning/retrieval/continuity/transactions; §§14–17 schemas/budgets/scenarios/invariants |
| `R2_COGNITIVE_INTEGRATION_VOLUME_III.txt` | Dependency order, experiments and release gates | §08 lines 342–384 Phase F; §09 lines 385–422 Phase G; §§10–11 lines 423–631 testing; §§12–15 measurements/failure/deployment/decisions |
| `R2_COGNITIVE_INTEGRATION_VOLUME_IV.txt` | Registry, persistent cache, attention, prospective memory, metacognition, learning, circle | §02 compatibility; §§04–06 registry/cache; §§07–09 attention/intent/metacognition; §§10–11 lines 276–343 concept development and circle; §§12–14 implementation/30 acceptance cases/decisions |
| `R2_COGNITIVE_INTEGRATION_VOLUME_V.txt` | NEW companion: extended history, semantic gaps, manifest and adoption contracts | Read all before extending current Phase F work; proposals are explicitly labeled |

Use the books as a connected design, not isolated requirements. When adding a table, trace its responsibility against II §08 and IV §03. When implementing a cognitive step, find its predecessor and consumer in IV §11. For a revision, consult II §10 and IV §09. For an inference or scheduling change, consult II §§07,11,15 and IV §07. For every completed workload, use III §§10–11 and IV §13 to design an observable acceptance case.

Do not copy illustrative schema names verbatim when the existing branch already implements the responsibility under another name. The early four-file proposal is logical architecture, not an instruction to create four additional files. The registry/cache extension in IV is a logical responsibility, not an instruction to build a second memory engine. Diagrams I-01 through IV-03 are conceptual; actual source and tests decide whether the arrows exist.

Read the implementation logs in chronological order after the books:
- `IMPLEMENTATION_LOG.txt` — early A–D work and integration, 1,247 lines at checkpoint.
- `IMPLEMENTATION_LOG_REGISTRY.txt` — shared registry and owner/revision checks.
- `IMPLEMENTATION_LOG_PHASE_E.txt` — owner-backed associative view.
- `IMPLEMENTATION_LOG_CACHE.txt` — persistent threads through Phase F; especially lines 1507–1684 for historical reduction, rotation, knowledge, comparison, cumulative review, expanded adoption, full inventory and latest extended semantics.
- Repository root `docs/manual-audit-log.md` — historical manual audit, including prior foreground bugs. Inspect relevant entries and underlying files; an old claim may have been superseded.
- `docs/rollout-readiness.md` and `docs/overnight-service.md` — existing release/service concerns; not deployment permission.

Books specify intended behavior; logs report actual changes and verification. If they conflict, inspect executable source and record the discrepancy. Do not retroactively rewrite an old log as if an experiment ran. Append dated decisions, including reason, alternatives, exact changes, evidence and remaining uncertainty. Volume V is a proposed implementation extension; it does not certify unbuilt features.

## 3. Branch custody and first working session

The GitHub comparison performed during this handoff found the executable checkpoint branch **450 commits ahead and three commits behind main**, diverged from merge base `4189c261f289a809b1b9a87dd7afc8ce32be058f`; observed main was `fbcbbaed937584bd7cf927a6bfefe8a0f29bc52f`. These are observations at handoff, not immutable current counts. There is no authorization to resolve the divergence now. Record any new changes and ask before integrating unrelated main work.

First actions in Work mode:
1. Obtain authorized checkout or existing repo access, identify repo and current branch and exact HEAD. Confirm clean/dirty status and list any uncommitted user work. Do not discard it. Inspect recent commits and compare against the executable checkpoint, accounting for this handoff's docs.
2. Read all books/logs and map the implementation path in the next section. Inventory actual filenames and build commands before compiling. Inspect include order, definitions and real call sites, not just API names guessed from this handoff.
3. Establish a reproducible baseline on an isolated machine/tree, preferably separate build targets, synthetic fixture files and no robot service started. If dependencies are missing, report and provision only the authorized test environment. Previous direct checkout in chat failed DNS; connector reads/writes succeeded. Work mode might have different access, so verify rather than assume that failure persists.
4. Build the legacy configuration and cognitive opt-in configuration. Current Makefile has default `COGNITIVE=0`, `TARGET=r2`, `COGNITIVE=1` -> `r2-cognitive`, `-DR2_ENABLE_COGNITIVE_INTEGRATION`, and extra `-lcrypto`. Defaults include C11, warnings as errors, libcurl, SQLite, pthread, json-c, PulseAudio and math. Example commands in an isolated tree: `make COGNITIVE=0 TARGET=r2` and `make COGNITIVE=1 TARGET=r2-cognitive`. Compiling is not permission to start the robot binary. Verify actual build paths and flags at current HEAD.
5. Compile and execute standalone relevant native C regression fixtures using their actual include/link requirements (typically root include, SQLite, OpenSSL and json-c as applicable). Use `-Wall -Wextra -Werror`, ASAN/UBSAN where compatible, and actual exit status. Record commands and compiler/library versions. Inspect any failing assertion's producer path; fix root cause, not the test expectation just to pass.
6. Fix confirmed baseline issues in recently integrated code before layering more work over them. Continue the detailed prioritized work below; do not spend the whole transfer only describing a plan.

## 4. Current implementation map and actual flow

The broad A–E infrastructure exists in the branch, with extensive isolated tests reported in the logs. Its presence is not a declaration that every phase is fully accepted. Follow the code from native owner to actual consumer.

| Responsibility | Start tracing here |
|---|---|
| Native record identity, bounds, reads | `r2_evidence*.h`, native owner readers, `r2_ci_revision.h`, `r2_ci_registry.h` |
| Canonical event/episode/active context | `r2_ci_episode.h`, `r2_ci_workspace*.h`, `r2_ci_turn_*.h`, `r2_ci_consolidation.h`, `r2_ci_delivery.h` |
| Recurrent scheduler and initialization | `r2_ci_runtime.h`, `r2_ci_scheduler_runtime.h`, `r2_ci_recurrent.h`, `r2_ci_coordinator.h`, guarded cognitive integration call sites in `r2.c` |
| Durable continuations | `r2_ci_thread*.h`, `r2_ci_concept_thread.h`, prospective trigger/attention paths |
| Candidate/formation and comparisons | `r2_ci_candidate.h`, `r2_ci_formation_index.h`, `r2_ci_formation_result.h`, `r2_ci_candidate_cues.h`, `r2_ci_cue_reconcile.h` |
| Classified historical evidence | `r2_ci_candidate_history.h`, `r2_ci_history_epoch.h`, `r2_ci_history_reduce.h`, `r2_ci_history_scan.h` |
| Metacognition, attention and canonical review | `r2_ci_metacognition.h`, `r2_ci_concept_review.h`, `r2_ci_concept_sources.h`, rotation/comparison cursor and gap headers, `r2_ci_knowledge_attention.h` |
| Explicit selected thought | `r2_ci_concept_selection.h` -> `r2_ci_concept_refresh.h` -> `r2_ci_reasoning_model.h` -> `r2_ci_reasoning_receipt.h` |
| Basis and learned relation | `r2_ci_basis_state.h`, `r2_ci_knowledge_intent.h`, `r2_ci_knowledge_result.h`, `r2_ci_knowledge_pending.h` |
| Bounded cumulative assessment/synthesis | `r2_ci_cumulative_review.h`, `r2_ci_cumulative_synthesis.h`, `r2_ci_cumulative_manifest*.h` |
| Extended catalog/native read | `r2_ci_inventory_state.h`, `r2_ci_inventory_build.h`, `r2_ci_inventory_page.h`, `r2_ci_inventory_native_state.h`, `r2_ci_inventory_native.h` |
| NEW extended semantic work | `r2_ci_extended_state.h`, `r2_ci_extended_assessment.h`, `r2_ci_extended_synthesis.h` |

This map includes filename families; verify exact current implementations. The critical chain to follow is:

```
Actual committed conversation/sensory/action event
  -> native owner + stable owner/generation/native ID
  -> registry observation and revision
  -> active reference and/or queued integration receipt
  -> original episode/candidate/relationship evidence index
  -> relevance/attention and canonical concept review
  -> selected durable thread, exact source refresh, bounded inference input
  -> explicit reasoning/assessment/synthesis decision
  -> checkpoint + immutable input receipt in workspace
  -> if explicitly authorized by evidence policy: pending knowledge intent
  -> bounded fresh dependency verification -> destination knowledge result
  -> source-bound later associative retrieval and reconsideration
  -> future actual experience committed by its native owner
```

Only bounded adoption is implemented at the last arrow into the persistent knowledge result. Extended synthesis beyond 42 roots does **not** currently authorize adoption. This is the connection we are finishing, not a reason to duplicate the whole pipeline.

### 4.1 Owner/store boundaries

Workspace owns durable thread identity/version, continuation notes, reasoning receipts, input slots, assessment and synthesis records, and pending intent metadata. Queue owns intermediate delivery/formation work and durable offer identities. Index owns canonical refs, revisions, owner registry, associative relation candidates/classifications, historical reduction/catalog materializations, and destination knowledge results. Native owner stores retain actual original observations, dialogues, action results, etc. Derived tables refer to them; native text should not be duplicated in all the derived stores.

The existing runtime preflights application IDs/schema versions, distinct stores and binding tokens; enables foreign keys on reopened connections. Its three initializations do not constitute a cross-file atomic transaction. Source-owner calls and model inference must happen outside derived write transactions. Single serialized owner prevents competing derived-store writes in the current contract; verify assumptions at each call site, do not claim global atomicity.

Cross-store delivery: persist intent, resolve actual dependencies, destination transaction records idempotent result plus exact evidence receipt, then acknowledge source. If crash between destination and ack, replay exact same operation rather than writing a duplicate or guessing success. Do not repurpose a local numeric row ID as global identity.

### 4.2 Current limits and why they exist

- Recent classification window: 32; recent comparison-cue window: 8. Old rows are retained, and history reductions/cursors provide additional coverage. These windows are not total lifetime history.
- Existing cumulative semantic path: 4–42 distinct Life Log roots. Original small direct learning path remains; mirror rows are dependencies, not extra votes. Reaffirmation and adoption are explicit separate choices with existing policy.
- Extended catalog: durable candidate-local observed epoch, high-water marks of full classification and cue ledgers, chained inventory fingerprint, distinct reference roles, keyset paging. One bounded catalog unit per maintenance step; no fixed lifetime array. Legacy reflexive endpoint IDs count once with both roles.
- Native sweep: freezes membership separately from observed content epoch; each step initializes, reads one dependency, or validates one receipt. Changed content can invalidate catalog while preserving frozen traversal. Membership/owner barriers can restart it. Missing/inadmissible source is explicit, not irrelevant. Final current catalog and observed epoch required before displaying validated coverage. This is sequential evidence, not a simultaneous native snapshot.
- Extended semantic review: a session bound to thread/start, candidate, target/journal tokens, complete catalog epoch/digest, canonical review digest and distinct root count. Next root is selected in reference order. Original reasoning receipt includes exact slot/key/revision/observation/digest. One explicit assessment per root with category support/contradict/irrelevant/uncertain and <=192 UTF-8 bytes rationale. Ordinary turns and decline do not consume it. New basis starts a new session; old records retained.
- Extended synthesis: two actual attributed assessment rationales at a time, prior synthesis and assessment-chain boundaries, <=512 UTF-8 bytes note. Odd final page handled. Per-page and tail/predecessor checks, not yet full-chain audit. No adoption at completion.
- Reasoning uses at most three actual user utterances, up to six source reads and an 8,192-byte JSON cap (`r2_ci_reasoning_model.h`). Native utterances above admission budget are not silently truncated. Extended synthesis currently uses one fresh utterance to fit rationale page. Optional JSON omitted for budget cannot authorize a choice. Private prompt is separate from startup identity prompt. Preserve existing response JSON options and classification validation.

Scheduler has six existing intent lanes: pending classification, candidate admission, history, knowledge, comparison reconciliation, extended inventory. Lane 6 round-robins candidates and handles one native/catalog unit. Existing historical revisit cadence is 900 seconds, not a promise every candidate completes by that time. Evaluate actual fairness, backlog, interruptions and foreground latency; don't add a seventh lane by default. Unit count is not a wall-clock guarantee.

## 5. Evidence of progress — accurately scoped

Latest implementation logs report isolated C boundary tests against actual SQLite/OpenSSL with simulated upstream dependencies and sanitizers. In particular:
- `538081b`: bounded cumulative manifest/adoption path; five roots/six dependencies and 2/2/1 synthesis pages, rollback/restart, provenance and disputed-evidence cases.
- `ca00b06`: complete catalog and native state boundary; 53 dependencies/52 Life Log roots, old cue and revision invalidation, unrelated changes, mirrors, restart and rollback. Native operations header was inspected but not executed.
- `3ce6497`: three extended semantic headers exact-blob boundary test reported 53 distinct Life Log roots/27 synthesis pages, rollback, restart, original receipt mismatch, changed basis and hash rejection, ASAN/UBSAN pass. Extracted SQL test also reported pass.
- Historical exact-blob IDs, test commands and temporary paths are recorded in `IMPLEMENTATION_LOG_CACHE.txt`. These prior temporary harness files were session-local; do not assume they are in the repository or accessible to Work mode. They do not replace a full-tree production build. This handoff itself did not rerun these tests.
- Authored production fixtures `tests/cognitive_extended_inventory_runtime.c`, `tests/cognitive_extended_semantic_runtime.c`, `tests/cognitive_expanded_adoption_runtime.c` and earlier new fixtures were **not compiled/executed in the preceding chat sessions** because full repo checkout failed DNS. Treat them as unverified code, not proof. Some older fixtures may need genuine updates for the six-lane scheduler or changed inventory conditions. Check exact signatures and setup, including owner schemas and init ordering, before running.
- No real robot/model behavioral acceptance, full migration matrix, full branch regression, or deployment verification is established at this checkpoint.

## 6. Priority backlog for Work mode

Do these in dependency order. Volume V expands the acceptance requirements. If a baseline defect blocks a later stage, fix that cause first and record it. Do not silently expand the scope.

**P0 — verify and repair the existing implementation.** Compile the real tree and latest native fixtures. Trace extended scope through selection begin/step/payload/current/save, catalog and registry invalidation, exact source receipt and checkpoint append. Audit header dependencies and struct size increases. Confirm that old paths still work when optional tables are absent and when extension is disabled. Audit the new source role mask, old manifest array capacity, rotation cursor continuity, and native state initialization. Confirm fixture helpers/signatures and actual row counts. Older tests may reflect old intent lane numbers or adoption eligibility; update only after verifying the intended semantics. Check original source receipts and review fingerprints after every native refresh. Confirm no source read/model call in a write transaction.

Potential issues to investigate, not assertions of proven bugs:
- Strict extended root order prevents later roots being considered when one has no admissible text. This is a known limitation, not something to solve by calling it irrelevant.
- Extended session continuation currently looks up the latest session by thread and matching basis. Check whether a temporary change in canonical review followed by a return to the same digest can resurrect a session; document explicit lineage/invalidation semantics. Revision epochs normally advance, but verify non-epoch review changes too.
- Extended synthesis verifies the current page and recent predecessor, not every older link. A later modification to an earlier receipt must be caught by a whole-chain audit before a result can become knowledge.
- Catalog/native coverage and semantic progress are independent. Do not require the periodic native sweep's transient pass number for every semantic checkpoint, nor treat old observed coverage as fresh native reads. Check if partial native read or missing registry revision causes repeated preparation retries and eventual fairness.
- Optional extended JSON can be removed for byte limits; check actual combined system/context budget, escaping expansion and one-utterance synthesis path. If no native utterance is available, do not manufacture one or silently assert semantic work.
- Review basis reaffirmation readback and adoption linkage in `r2_ci_basis_state.h`/`r2_ci_knowledge_result.h`; verify immutable result/source provenance and status rather than trust a sidecar row alone.
- Check history/cue reconciliation progress under ongoing appends, old-schema bootstrapping, stale cache rows, mirror lineage and global vs local invalidation. Bounded returned rows are not proof of bounded query cost; inspect query plans and measure on large synthetic history.
- Verify original foreground second-turn context, diary persistence, normal startup versus diagnostic launch, false camera/mic unavailable/garbled classifications and split text/vision model routing as regression obligations. These historical issues were reported by the creator; do not assume they remain or are solved without evidence.

**P1 — explicit unresolved-gap traversal and reassessment (the immediate new work).** Add an additive durable distinction between visited/attempted, unresolved, and semantically assessed. Record exact root/basis and observed reason for missing/unavailable/no-text. Allow later roots to be considered, without fake semantic categories, advancement on mere quota omission, or automatic knowledge eligibility. Maintain durable revisit eligibility, stable ordering, bounded scheduling and accurate counts. A corrected/reappearing source must invalidate the appropriate observed basis or support explicitly validated reassessment. Retain prior interpretations as historical receipts. Prefer reusing the existing native sweep and gap conventions; do not run duplicate owner calls just to create a second ledger. See V §§03–05.

**P2 — whole-chain audit.** Build resumable validation over assessment and synthesis history, bound to exact session, catalog, latest checkpoint, generation tokens and revision receipts. Start at seed and verify every ordinal, native source membership, source identity, reasoning slot, original observation, digest, disposition, hash and page link. Distinguish missing/gap/corrupt/mismatched from completed. Include old-chain tampering before the tail, skipped ordinal, duplicate root, wrong source/slot, changed earlier rationale, wrong synthesis predecessor, mixed operation and interrupted validation. A final completion receipt must be tied to the exact audited boundary; don't just count rows. See V §06.

**P3 — transferable extended manifest and explicit adoption.** Preserve the existing direct and 4–42 root paths. Extend provenance without fixed full-history arrays or unconstrained transaction/model context. Store normalized durable manifest pages with stable identity, original assessment observation distinct from delivery observation, mirror dependencies, complete synthesis and explicit decision. Verify source and index manifest independently. Use an explicit optional model decision on a visible, complete, validated synthesis; completion alone never adopts. Start conservatively with existing eligibility and no unresolved, stale, contradictory or uncertain evidence; verify actual current policy and record any deliberate policy change. No extended adoption until P1/P2 integrity and coverage work. See V §§07–08.

**P4 — owner-backed delivery and feedback.** Integrate extended intent into the existing knowledge lane, bounded native dependency refresh and revision checks, idempotent destination commit then source ack. Use stable delivery identity and exact replay. Keep pending on recoverable unavailability; mark changed basis obsolete/reconsider by actual evidence. Do not expose partial destination as a learned relation. Exercise restart at every boundary and workspace replacement, then prove the learned result influences subsequent real associative retrieval/context and that later contrary native evidence changes its state. Do not train a fixed answer. The circle closes only when actual output is consumed by the subsequent path, not because a table was added.

**P5 — Phase F integration evidence and Phase G preparation.** Run the full native/regression set, offline conversation/model-fixture flow and migration fixtures. Verify both modes, disabled/missing derived stores and old installs, exact native IDs/text, stable logical owner authority, quotas, latency, cancellation and backlog. Record the still-unverified real-host gates for the creator and original developer. Do not enable by default, merge main or install anything as part of this temporary transfer.

## 7. Regression inventory and concrete verification workflow

At minimum inspect the actual test file and its dependencies, compile, run and record result for the following groups. These names were confirmed in the current branch diff.

- Foundations: `tests/cognitive_evidence_runtime.c`, `cognitive_evidence_identity_runtime.c`, `cognitive_evidence_scoped_runtime.c`, `cognitive_evidence_budget_runtime.c`, `cognitive_revision_runtime.c`, `cognitive_registry_runtime.c`, `cognitive_episode_runtime.c`, `cognitive_workspace_runtime.c`, `cognitive_consolidation_runtime.c`, `cognitive_delivery_runtime.c`.
- Integration and cache: `cognitive_runtime_prepare_runtime.c`, `cognitive_coordinator_runtime.c`, `cognitive_scheduler_runtime.c`, `cognitive_recurrent_runtime.c`, `cognitive_workspace_handoff_runtime.c`, `cognitive_thread_runtime.c`, `cognitive_thread_owner_runtime.c`, `cognitive_thread_reconcile_runtime.c`, `cognitive_attention_runtime.c`, `cognitive_prospective_runtime.c`, `cognitive_turn_bridge_runtime.c`, `cognitive_turn_feed_runtime.c`, `cognitive_turn_scan_runtime.c`, `cognitive_turn_queue_scan_runtime.c`.
- Relation/reasoning: `cognitive_association_runtime.c`, `cognitive_candidate_runtime.c`, `cognitive_candidate_history_runtime.c`, `cognitive_formation_runtime.c`, `cognitive_concept_continuation_runtime.c`, `cognitive_reasoning_runtime.c`, `cognitive_knowledge_attention_runtime.c`, `cognitive_knowledge_learning_runtime.c`, `cognitive_cue_reconcile_runtime.c`, `cognitive_comparison_rotation_runtime.c`.
- Latest extended chain: `cognitive_cumulative_review_runtime.c`, `cognitive_expanded_adoption_runtime.c`, `cognitive_extended_inventory_runtime.c`, `cognitive_extended_semantic_runtime.c`.
- Native foreground and existing subsystem regressions: use the exact tests in III §10 and audit log. Inspect actual requirements for `r2_conversation_context_runtime.c`, `r2_offline_conversation_integration.py`, `inference_request_runtime.c`, `recall_reflection_runtime.c`, `life_log_legacy_schema_smoke.c`, and relevant log/audio/visual/diary/action tests. Names in the original workbook are historical; confirm they exist and have not changed.
- Enumerate all remaining tests from the checkout; this list is a starting map, not permission to skip files. Verify source-level ownership on every relevant success/failure path.

For each acceptance case record: HEAD, file/function path, original owner data/IDs/revisions, expected and actual outcome, original and derived rows, command/exit code, fixture provenance, any mocked dependencies, sanitizer output, unresolved failure. Use III §10 levels L0–L5. A test that merely inserts a row directly is a schema/ledger test, not end-to-end proof. A simulated model response is parser/continuation proof, not real model reasoning. A successful build is not proof of startup, response continuity or scheduler fairness.

Suggested isolated workflow: build both configurations; compile native fixtures in temporary directory; run fixtures using synthetic native DBs and actual readers; test failure injection/rollback/restart; measure on same small and large corpus; run offline conversation fixture without real devices. Check `PRAGMA foreign_key_check` and integrity checks on fixture stores. Use exact expected row contents, not just count > 0. Never run migrations against the user's live source stores during this assignment.

## 8. Return protocol — mandatory

Keep the work on the existing branch and commit coherent changes with meaningful messages. After each substantial slice append to `IMPLEMENTATION_LOG_CACHE.txt` (or create a new dated implementation log linked there). Reference the exact workbook sections and acceptance case IDs. A code change with unknown test status is permitted to be recorded as unverified; claiming it passed is not.

Before the creator moves back to the original conversation, create or update `docs/cognitive-integration/WORK_MODE_RETURN_HANDOFF.md` with:
1. Starting and ending HEAD, branch, commit list/compare range, changed files, actual dirty state, and whether any unrelated branch changes appeared.
2. Exact completed work, what paths now connect, what decisions changed and why, and what is still only proposed. Separate implemented, manually traced, compiled, unit-tested, native-tested, offline model-fixture-tested and not verified.
3. Test matrix with exact commands, tool/compiler versions, exit codes, fixture data/setup, failed cases, stack traces or relevant logs. Commit useful portable regression tests, not local binary artifacts, secret data or live databases.
4. Open defects with file/function, reproduction, causal analysis, affected invariants and proposed next fix. Include blockers and rejected approaches.
5. Next action in dependency order, actual current session/cursor/schema contracts and any new migration requirements. Explain how to resume without restarting the project or overwriting recent work.
6. Updated acceptance matrix for III §§10–11, IV §13 and V §10, plus untouched Phase G/release gates. No deployment or main merge unless separately authorized.

Do not say “all done” because the transfer time ran out. Do not create a new competing architecture as a substitute for reading the current code. The goal is to hand back a stronger, inspectable continuation of the same R2 project.

**Begin with P0, then P1.** If Work mode can complete more, proceed P2–P5 in order, retaining the creator's scope and actual verification record. The original developer will resume at the return handoff, not restart the workbook.
