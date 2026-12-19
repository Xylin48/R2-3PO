# R2-3PO Phase G return handoff — Audit 8718

## Revision and result

| Item | Verified result |
| --- | --- |
| Repository and branch | `Xylin48/R2-3PO` · `phase-g/migration-resource-evaluation-2026-12-13` |
| Incoming checkout for Audit 8718 | [`dbdea102390fb93bfa9492230764b54d62de3407`](https://github.com/Xylin48/R2-3PO/commit/dbdea102390fb93bfa9492230764b54d62de3407) |
| Latest source and pre-handoff tip | [`4b0ff10af8738b5c4bf1756f5e64caac37c67a1d`](https://github.com/Xylin48/R2-3PO/commit/4b0ff10af8738b5c4bf1756f5e64caac37c67a1d) |
| Historical executable baseline | [`d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc`](https://github.com/Xylin48/R2-3PO/commit/d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc), tree `0dec06b31f62958676dc847311ef8a5435414ecd` |
| Source implementation | 55/55 → 55/55 (100%) |
| Formal acceptance | 4/11 → 4/11 (36.36%), G02/G05/G06/G10 |
| Prerequisite groups | 25 executed, 18 partial, 12 blocked both before and after |
| Deferred | G12 |

[Source diff](https://github.com/Xylin48/R2-3PO/compare/dbdea102390fb93bfa9492230764b54d62de3407...4b0ff10af8738b5c4bf1756f5e64caac37c67a1d) · [Acceptance ledger](PHASE_G_ACCEPTANCE_CLOSURE.md) · [Implementation log](IMPLEMENTATION_LOG.txt) · [Original native closure sequence](PHASE_G_NATIVE_HANDOFF.md#current-phase-g-closure-sequence)

Three source commits follow Audit 8717. This return commit appends Audit 8718 to the existing ledger and implementation log and updates this return file. Regular ChatGPT owns the separate outgoing `handoff.md`. Read the branch ref to identify the documentation commit containing this file.

## Completed source work

Resumed from `dbdea102390fb93bfa9492230764b54d62de3407` after the creator rejected the early return. Located prior Work Mode revision `66532b28587d8d2309f4815de245e0471acebe47` and the exact historical Git object `d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc` (tree `0dec06b31f62958676dc847311ef8a5435414ecd`). Recovered all 735 tracked files for the selected Phase G tree in an isolated source-only workspace. Every file matched the pinned Git blob bytes. Reused original evidence bundles, including 870tm/870tn, where the bytes matched Git. The selected candidate is a verified source tree, without its local Git commit metadata. The historical commit was archived from its retained local Git repository. Direct Git access to the branch remains separate from the verified GitHub ref and exact working files.

- **G01-A9 and G02 source reconciliation.** [`dc9a955b6ac2fdcba53f6d17e83e665ba799f1f0`](https://github.com/Xylin48/R2-3PO/commit/dc9a955b6ac2fdcba53f6d17e83e665ba799f1f0) updates `tests/r2_cognitive_runtime_objects.py:source_receipt` pins. `verified_topology_catalog` invokes `compare_runtime_inventory` with `complete_objects=True`, and the combined compatibility verdict requires its `matched` status. The reviewed `r2_ci_registry.h` and `r2_ci_revision.h` pins predated the unavailable-source retry modes. Exact old-to-current header diffs show only retry and wrapper logic changes, with identical schema declarations. All 43 current initializer pins and 15 application boundary pins match. [`4b0ff10af8738b5c4bf1756f5e64caac37c67a1d`](https://github.com/Xylin48/R2-3PO/commit/4b0ff10af8738b5c4bf1756f5e64caac37c67a1d) adds a targeted regression in the existing topology inventory suite that checks the actual current source root. The previously accepted executable G02 catalog retains its historical scope.
- **G03/G04 matched host and rollback, G07-A2/A5, G09-A2/A10/A11.** [`90a2cb71322cb5c5a560ad89226a8150feb8aa24`](https://github.com/Xylin48/R2-3PO/commit/90a2cb71322cb5c5a560ad89226a8150feb8aa24) applies the existing complete-archive check to `full_native_checkpoint._execute_archive`, `restore_runtime.source_case/exercise` and `prepared_host_runtime.preserved_native`. A published-only snapshot could previously omit an extra pending-only native turn after a normal stop. The deliberately refused archive publication now identifies the one allowed pending-only event explicitly. The derived-only pending cohort still consists of published native rows. The disabled relocated run now binds its sole new event to the exact scripted user and reply, and the existing enabled continuity and ACK checks remain in force. The qualifying native checkpoint retains its source conversation receipt.
- **G08-A3.** [`4b0ff10af8738b5c4bf1756f5e64caac37c67a1d`](https://github.com/Xylin48/R2-3PO/commit/4b0ff10af8738b5c4bf1756f5e64caac37c67a1d) fixes `mixed_adoption_matrix.execute`: loopback startup ran outside its failure recorder, and a success line could precede a failed model server cleanup. The existing matrix now records those failures and publishes success after cleanup; the seven scenarios and 21 per-mode host trials are unchanged.
- **G11 readiness.** Reconciled the V40 paired cache path, distinct SQLite profile, restart inputs, and model replay/quality against the candidate and pinned local historical archive. All six selected original SQL literal sequences occur exactly once in each source tree. Existing model replay deliberately preserves usable contexts when resource acceptance fails; it propagates the failed workload status and provides no comparative acceptance credit in that case.

Verified the patched candidate tree again, all 735 tracked entries and all six changed Python blobs. Python AST parsing succeeded on the six changed blobs; the launcher's shell syntax was checked with `bash -n` without launching it. Reviewed the existing normal/forced archive paths in `r2.c`, `Log.c`, the archived fixture wrappers, both layouts' rollback/projection continuations and the V40 report readers. No production C or launcher bytes changed, and no runtime or acceptance workload, R2 build, CI, live deployment, fixture, regression or model ran. Prior output records show 870tk ordinary and sanitizer combined runs stopped at original loopback startup. Audit 870tm's retained preflight records also show loopback and LeakSanitizer process inspection unavailable in that past environment; current host capabilities remain to be confirmed.

## Fixed workbook inventory carried forward

No criterion or gate advanced in executable status in Audit 8718. Source corrections advance the existing G01-A9, G02 provenance, G03/G04, G07, G08 and G09 readiness routes at the commits above. G11 source integration was checked alongside the existing workload. Reuse the current closure sequence and keep each verdict within its named evidence scope.

| State | Exact prerequisite groups |
| --- | --- |
| Executed (25) | G01-A1/A4, G02-A1–A9, G03-A4, G07-A1, G08-A2, G09-A3–A9, G11-A1/A2/A4/A5 |
| Partial (18) | G01-A2/A3/A5/A6/A7/A8, G03-A1/A3, G04-A1/A3/A4/A5, G07-A3/A4, G08-A1, G09-A1/A2/A10 |
| Blocked (12) | G01-A9, G03-A2, G04-A2, G07-A2/A5, G08-A3/A4/A5, G09-A11, G11-A3/A6/A7 |

- Preserve [870tk](evidence/870tk/README.md) for G02 and the compatibility starts, transitions, prefix, refusal and recovery evidence. G01 still needs the combined scripted dialogue, exact action/linked Diary and clean shutdown verdicts.
- Preserve [870tl](evidence/870tl/README.md) and [870tm](evidence/870tm/README.md) for one-file DELETE/WAL, original rollback, both executable projection recovery cuts, G07's native-only 32 ordinary and 32 sanitizer cases, G08's 18 matched scripted owner trials and G11's 9/9 regeneration. The sanitizer checkpoint evidence used leak detection disabled. Reuse the earlier 36/36 delivery observations and G05/G06/G10 scopes.
- Preserve [870tn](evidence/870tn/README.md) for G09-A3–A9 and the shared G01-A8/G09-A1 cross-version and both-journal evidence of 20 ordinary and 20 sanitizer cases. The sanitizer runs used leak detection disabled. The remaining shared verdict must have leak checking enabled.
- The 40 planned V40 trials have no qualifying timed result. Keep uninstrumented trials, separate SQLite profiling and actual model replay/review distinct. No topology choice is authorized.

## Next operation

The next outstanding workbook operation is preflight for the original user-owned executable sequence, beginning with the combined G01 compatibility runner. Reconcile any later source changes and fix concrete defects found in acceptance within the existing workbook scope. The recovered exact candidate source files were verified in scratch. The final run needs a clean Git checkout with the selected candidate commit and original historical baseline locally available for git archive.

On the authorized disposable Linux host, preflight a clean checkout of the selected Phase G tip and the actual local historical commit object. Verify `git status --short --branch`, `git rev-parse HEAD`, and `git cat-file -t d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc` (expect `commit`). Compare the selected tip with the Audit 8718 source tip above. Use the 8716 blob inventory only for unchanged files and the exact current tree for the six edited files. The runners archive those local Git objects. The stale worktree from this session is unsuitable for that preflight.

Use Python with `tarfile.extractall(filter=...)`, `hashlib.file_digest`, and assertions enabled, plus the Linux C compiler and development libraries for libcurl, SQLite, json-c, PulseAudio (including pulse-simple) and OpenSSL libcrypto. The fixture builds set private workspace and Diary roots. Use the original scripted IPv4 loopback fixture on 127.0.0.1, with at least one of 11435/11434 available. Keep room for the separately retained archives, binaries, logs and databases. Full sanitizer acceptance additionally requires working LeakSanitizer process inspection. V40's controlled SQLite cache test needs Linux page-residency and advisory eviction support on its disposable filesystem. For the later model replay, use the exact archived model tag (the selected `r2.h` names `llama3.1:8b`) and the installed immutable 64-hex digest served by the intended local Ollama instance. Check the actual archived tag and detector results before claiming evidence. These host capabilities were not exercised in this pass.

When the creator authorizes execution or runs it, choose `out` as a fresh absolute private directory outside the checkout, with empty ordinary and sanitizer subdirectories and parent paths free of symlinks. Preserve stdout, stderr, status and raw files. Begin with the existing command:

```bash
candidate=$(git rev-parse HEAD)
python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" --native-owners --migration-closure --output-dir "$out/compat"
```

Then follow [Current Phase G closure sequence](PHASE_G_NATIVE_HANDOFF.md#current-phase-g-closure-sequence) for the separate G01 sanitizer result, the one shared pending leak-enabled run, prepared ordinary/sanitizer host, qualifying checkpoints and relocation, mixed adoption, 40 paired V40 trials, separate SQLite profile, and pinned inference with independent review. G04-A5's qualifying restored-cut conclusion depends on G07. Retain independent evidence from successful stages even if a later stage fails. Keep the physical installation, production stores, main and deferred work outside the acceptance run.

## Copyable continuation prompt

> Continue R2-3PO Phase G from [R2_PHASE_G_RETURN_HANDOFF.md](https://github.com/Xylin48/R2-3PO/blob/phase-g/migration-resource-evaluation-2026-12-13/docs/cognitive-integration/R2_PHASE_G_RETURN_HANDOFF.md) on `phase-g/migration-resource-evaluation-2026-12-13`. Read Audit 8718 and reconcile the actual branch tip against the verified source commit `4b0ff10af8738b5c4bf1756f5e64caac37c67a1d`. Preserve existing workbook criteria and evidence. The first outstanding operation is clean disposable-checkout preflight, followed by the original G01 combined compatibility sequence under my authority. Review concrete acceptance failures against the original requirement and carry the other independently actionable work forward. Use `handoff.md` for the next outgoing Work Mode assignment when needed.
