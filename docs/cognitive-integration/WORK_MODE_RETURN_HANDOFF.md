# Work Mode return handoff — Phase G, Audit 848

Repository: `Xylin48/R2-3PO`
Branch: `phase-g/migration-resource-evaluation-2026-12-13`
Starting HEAD: `26061787ba038d07b91c18e05e753036fd53c584`
Last source/fixture commit: `11d5eff5596c899495c3b34d93b694ced988f5ce`
Scope documentation commit: `8ea8281de0ef4cad93f65c34fe84e8a1980cff60`
Implementation-log commit: `a62bbe98c86c97fadbe33c1ef913c297843256ec`
Next audit: **849**.

Verify actual branch HEAD before continuing; never reset to a handoff checkpoint. This handoff's own commit follows the implementation-log commit. Read READ_FIRST.txt, all five workbook volumes and implementation logs (especially IMPLEMENTATION_LOG_CACHE.txt), and current Phase G scope. The Audit 830 handoff is preserved at the starting HEAD; earlier Audit 769 instructions identify historical exact build/fixture reproduction. Current files and logs take precedence. Full historical cache review is still outstanding.

## Completed implementation and regression definitions

| Audit | Commit | File and change |
|---|---|---|
|831|d8f6de2ebe6532103a687c200dfed87643ae6c31|r2_ci_turn_context.h: shared original foreground discovery/review/current adoption; explicit shared-layout index namespace.|
|832|795efd368773cd58986639a0158f7b08be8034e2|Same header: exact original text formatting with portable formatter; shared native cue digest validation.|
|833|23df1385319ca22d0ffd238397c8406c679b671a|r2.c: original caller adopts shared formatter and native validation.|
|834|1b2d60f0d4079d9006edc6adfec07c9afac44125|tests/r2_ci_single_file_foreground_experiment.h: detached counted cue context.|
|835|648459ac8118118944b96ff6f887cb917098b346|r2_ci_turn_context.h: original two-cue selection and committed-turn bounds.|
|836|034372ad06d8817082bec032be6610f9d90ac04d|r2.c: original caller routes through shared selection and bounds.|
|837|e7af8ee12dd7e832f559cbe8d6ea7b476b54b11b|tests/r2_ci_single_file_formation_experiment.h: detached automatic admission using native cue digest and committed bounds.|
|838|f3d82622e8ec1c0888a0f3ea5e3c183cc11cb0c8|tests/cognitive_single_file_binding_runtime.c: actual-byte context, wrong layout, stale cue regression definitions.|
|839|3e79cea1a4dca6b23fdb81c53a6342b98c7e3883|Same fixture: native select/admit, stale/uncommitted cue, duplicate admission.|
|840|13f71137f9aa2e62e75c8c966d00cdad86759365|Same fixture: C11 initialization cleanup.|
|841|0509627935f9330248bb64372d71490f8269effd|r2_ci_turn_context.h: first-delivered relation feedback.|
|842|b9bd802f9202a5809e375d023b646cf9d7f2f08b|r2.c: original caller uses shared first-delivered helper.|
|843|e9bfb99ca4819a5d47c2f0c1aa4742a58d0fad42|Binding fixture: first delivered feedback, retrieval alone cannot redirect, later phases cannot replace.|
|844|97afa74acd1528ca21936f264df51ac33ee357c7|tests/r2_cognitive_projection_experiment.py: isolated source row event capture, lineage and validation.|
|845|250a0f2ced85a47f633de078f6a40b4831dfc71b|tests/r2_cognitive_projection_experiment_test.py: five isolated tests.|
|846|7f52f39442a0ab528d94400ed4f5936d8b7078e4|Capture module: owned-transaction read_next_tx/head_tx.|
|847|f880c4b25a1813a36f128d0cefbfa6e69234eda7|tests/r2_cognitive_projection_delivery_experiment.py: independent target commit with receipt and separate source acknowledgment, exact replay, bracketed caught-up comparison.|
|848|11d5eff5596c899495c3b34d93b694ced988f5ce|tests/r2_cognitive_projection_delivery_experiment_test.py: eight isolated two-file delivery tests.|

Source/fixture delta: 18 commits, nine files (five modified, four added), +1152/-109, no removals. Original formatter body compared against extraction with exact call substitution. No production topology switch, main merge, deployment, physical R2 launch, unrelated subsystem work, or allocation redesign.

## Actual verification

Local command:
```
cd /tmp/r2-phaseg-projection
python3 -m py_compile r2_cognitive_projection_experiment.py r2_cognitive_projection_delivery_experiment.py
python3 -m unittest -v r2_cognitive_projection_experiment_test r2_cognitive_projection_delivery_experiment_test
```
13/13 passed in 0.237 s. Local git blob hashes matched committed files:
- capture module: 04805d1e3f5b361c50e3b6b4ca9a9684c96e0a50
- capture test: e82b8829c7a54e63aa4ba371d55e060b3adc2869
- delivery module: 9f6d3cd87fbbcbb1885e2de52865365000dda6e0
- delivery test: f5ac07d309cded0d34e352d968eba76070d9a2b9

Capture tests cover exact row images, rewind, rollback, REPLACE, malformed prefix, wrong lineage/schema and recursive-trigger contract. Delivery tests cover close/reopen after destination commit before acknowledgment, denied receipt rollback, denied acknowledgment replay, divergent before-image/early acknowledgment, FK delete refusal, trigger mutation after receipt rollback, divergent caught-up rows, rewind. These use transcribed existing canonical table DDL with minimal isolated witnesses and two actual SQLite files. Not full prepared-role acceptance, nor a process-kill or power-loss test.

Environment: github.com DNS lookup exits 2; libpulse pkg-config exits 1; cc Debian 14.2.0-19 available; no exact local checkout. GitHub source accessed via connector. New C changes and C fixture definitions not compiled or executed. Historical 55/55 at Audit 769 is not current acceptance. Full historical cache review still open.

## Four-file design boundary

Existing ci_change notifications omit certain exact reference mutations, registry deletes, and observation rewinds. Do not repurpose them as authoritative projection. Prototype captures typed old/new canonical rows for ci_ref, ci_owner_probe and ci_source_revision, without changing production journal. It requires recursive_triggers=ON, validates exact capture/guard schema and source lineage; destination has independent experimental knowledge application ID 0x5232434B and token, pinned zero-event seed digest and separate receipt/ack commits. These are experimental decisions, not selected production architecture.

Current implementation delivers individual row events, **not original source transaction groups**. No semantic consumer may see partial prefixes. Bracketed caught-up checks are not a global atomic freshness fence. Cross-role ref rewrite/delete/replace constraints remain unresolved; target FK refusal is a blocked operation, not equivalent behavior. Repeated schema checks, whole-prefix counts and whole-cut hashes are conservative, unmeasured costs.

## Continue in dependency order (Audit 849)

1. Obtain exact checkout and dependencies; follow historical handoff exact build/fixture instructions. Run strict builds and actual native fixtures; do not launch the linked R2 executable:
   ```
   make TARGET=/tmp/r2-phaseg-build/final-r2
   make COGNITIVE=1 TARGET=/tmp/r2-phaseg-build/final-r2-cognitive
   python3 tests/r2_cognitive_single_file_test.py
   python3 tests/r2_cognitive_topology_inventory_test.py
   python3 tests/run_cognitive_runtime.py --timeout 360
   ```
   Resolve any compile, fixture, or behavioral defects. Cover positive extended 53-root reasoning/offer path, ordinary/cumulative learning, four delivery flights, populated cues, actual foreground context and Audit 819–843 regressions.
2. Implement source transaction group envelope captured and committed with its member events; atomic destination group application and one exact group receipt/ack. Keep complete event identities, commit ownership, rollback, replay and fault cases. Explicit writer routing and recursive trigger contract. Do not use row events alone as groups.
3. Implement authoritative reference allocation and resolve cross-role FK mutation constraints, preserving old semantics; no independent knowledge allocation. Use actual 15/38 schema partition, 15 cross-file FKs to ci_ref and 79 trigger accesses; map each local invalidation and preserve true evidence/epoch semantics.
4. Construct and verify full prepared split catalog, all role identity/seal checks, source/target initialization and restore windows, source-head/target-state semantic fence and actual C wiring. Keep all five native source owners unchanged, baseline three-file architecture unchanged by default.
5. Run matched semantic and resource comparisons only after equivalence; complete CI-22, CI-21/23, V37/V40 sustained acceptance and restoration/rollback. No premature topology selection.
6. Finish full historical cache review, update logs per actual changes and tests. Continue substantive work; handoff only when necessary.

