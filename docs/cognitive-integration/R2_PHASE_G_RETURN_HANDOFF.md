# R2-3PO Phase G return handoff — Audit 8717

## Revision and result

| Item | Verified result |
| --- | --- |
| Repository and branch | `Xylin48/R2-3PO` · `phase-g/migration-resource-evaluation-2026-12-13` |
| Requested incoming checkpoint | [`b7ed8385ea42ca77064dd1f65d47c42051cdd962`](https://github.com/Xylin48/R2-3PO/commit/b7ed8385ea42ca77064dd1f65d47c42051cdd962) |
| Verified pre-handoff tip | [`f76f72ce662f2b334577bdd75aa6de0ebd1e24ef`](https://github.com/Xylin48/R2-3PO/commit/f76f72ce662f2b334577bdd75aa6de0ebd1e24ef), two commits ahead of the incoming checkpoint, zero divergence |
| Unchanged source evidence anchor | [`cc70aff4733f31ca3194f7cc02c2c0b39bea3b0e`](https://github.com/Xylin48/R2-3PO/commit/cc70aff4733f31ca3194f7cc02c2c0b39bea3b0e) (Audits 8715–8716) |
| Historical executable baseline | [`d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc`](https://github.com/Xylin48/R2-3PO/commit/d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc), tree `0dec06b31f62958676dc847311ef8a5435414ecd` |
| Source implementation | 55/55 → 55/55 (100%) |
| Formal acceptance | 4/11 → 4/11 (36.36%), G02/G05/G06/G10 |
| Prerequisite groups | 25 executed, 18 partial, 12 blocked both before and after |
| Deferred | G12 |

[Comparison from incoming checkpoint](https://github.com/Xylin48/R2-3PO/compare/b7ed8385ea42ca77064dd1f65d47c42051cdd962...f76f72ce662f2b334577bdd75aa6de0ebd1e24ef) · [Comparison from source anchor](https://github.com/Xylin48/R2-3PO/compare/cc70aff4733f31ca3194f7cc02c2c0b39bea3b0e...f76f72ce662f2b334577bdd75aa6de0ebd1e24ef) · [Acceptance ledger](PHASE_G_ACCEPTANCE_CLOSURE.md) · [Implementation log](IMPLEMENTATION_LOG.txt) · [Original native closure sequence](PHASE_G_NATIVE_HANDOFF.md#current-phase-g-closure-sequence)

The two intervening commits changed the outgoing assignment and intentionally retired the old return file. This commit writes the new return file and appends the scope of Audit 8717 to the existing ledger and implementation log. It has no source, fixture, evidence-bundle or outgoing handoff changes. The commit containing this file follows the pre-handoff tip above. Read the branch ref to identify the actual resulting commit.

## Source integration review

Read the outgoing assignment and used READ_FIRST, Volumes I–V, the source obligations, acceptance ledger, execution trace, relevant implementation history and native closure sequence. Volume II's owner and recovery contracts, Volume III §§09, 11–14, Volume IV's backward compatibility and restart controls, and Volume V's durable delivery and V38–V40 criteria governed the review. The older date-stamped checkpoints keep their historical scope. The 870tn inventory and 8716 evidence govern current accounting.

- Selected source came from the pinned GitHub tree. All 11 blob IDs recorded in 8716 match. The Python review read 67 blob-identity-verified modules reached from the ten closure entry points. Across them, 233 distinct local import edges and 591 named local import occurrences resolved in source. Path checks matched the literal C/Python runner paths to the selected tree. This reused the 8716 compile-only verdict. It added a transitive source lookup, without importing the modules.
- The quoted-include walk found all paths through 219 files for the candidate production core and literal fixture paths, 127 for the baseline core, and the separate dynamic checkpoint fixtures and baseline pending fixture include trees. This covers the checked repository-relative workspace headers. It leaves system headers, libraries, compiler flags at build time and host behavior for the disposable host. The old `tests/cognitive_extended_semantic_runtime.c` has the exact expected pending seed blob `fcd0bff4f365d74f8d38f94ea7fcf3eb1666dcd7`.
- The local checkout is on `audit/foreground-action-context-2026-12-04` with five modified tracked files. Neither Phase G nor the historical baseline object was available there, and the shell could not resolve github.com. The existing checkout was left intact. GitHub verified both immutable revisions, but this pass could not verify a clean runnable checkout of them on the final host.
- No concrete source defect or unapplied patch remains from this scoped review. No R2 source build, fixture, acceptance test, regression, benchmark, CI, model inference, Python module import or raw evidence archive execution ran. Prior raw artifact hashes and results are preserved at their recorded revisions. They were not independently rehashed here.

| Existing runner under `tests/` | Boundaries inspected |
| --- | --- |
| `r2_cognitive_compatibility.py`, `r2_cognitive_compatibility_common.py` | `main`, `archive`, `launch_archived`, `execute_archived`, `run_archived_matrix`; pinned historical and candidate archives, combined native-owner and migration flags, verdict receipt and failure propagation. |
| `r2_cognitive_pending_compatibility.py` | `baseline_seed_source`, `execute_archived`, `cases`; same candidate reader source against both header revisions, both input producers, both journals, and leak detection enabled in sanitizer mode. |
| `r2_cognitive_prepared_host_runtime.py` | `exercise`, `matched_foreground`, `rollback_original`, `failed_archive_and_interrupted_host`, `projection_restart`; common sealed input, separately built layouts, exact action/Diary and current projection ACK, native capacity, failed publication and all three interrupt/restart routes. |
| `r2_cognitive_full_native_checkpoint.py`, `r2_cognitive_prepared_set_checkpoint_runtime.py`, `r2_cognitive_restore_runtime.py` | `_execute_archive`, `run`, `source_case`, `exercise`, `resume_restored`; qualifying action and linked Diary, 32 cases per mode, separate relocated continuation. Each existing runner creates its own stopped input; the relocation command does not take a checkpoint output path. |
| `r2_cognitive_mixed_adoption_matrix.py` | `SCENARIOS`, `run_trial`, `verify_semantic_matrix_transcripts`; seven default scenarios, three placements, retained common/final archive membership and stopped restart-cut attribution. |
| `r2_cognitive_cross_revision_workload.py`, `r2_cognitive_cross_revision_plan.py`, `r2_cognitive_reproducible_workload.py`, `r2_cognitive_workload_args.py`, `r2_cognitive_workload_execution.py` | `main`, `execute`, `cross_revision_plan`, `run_revision`, `parse_workload_args`, `execute_workload`; wrapper argument boundary, 40 uninstrumented cold/warm trials and a separate candidate-only SQLite profile. |
| `r2_cognitive_model_replay.py`, `r2_cognitive_model_quality.py` | `load_matrix`, `model_identity`, `replay`, `summarize_review`; retained `cross/run` inputs, exact loopback tag/digest and independent evidence-bound review. |
| `r2_offline_conversation_integration.py`, `r2_service_signal_integration.py` | `serve`, `compile_core`, `runtime_environment`, `SOURCES` and `LIBS`; loopback ports 11435/11434, private compile-time workspace, SQLite profile add-on and native link dependencies. |

## Fixed workbook inventory carried forward

No criterion or gate advanced in executable status in Audit 8717. The source integration review completes the source-only assignment. Reuse the current closure sequence and keep each verdict within its named evidence scope.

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

Source/readiness review is complete within the checked scope. The next operation is the original user-owned executable sequence, beginning with G01 combined compatibility. Regular ChatGPT can reconcile a newer branch tip and help prepare or review the existing runs. Start new source work only if newer changes or a concrete acceptance failure identify an original criterion that needs correction. No more source audit is required at the same source tree.

On the authorized disposable Linux host, preflight a clean checkout of the selected Phase G tip and the actual local historical commit object. Verify `git status --short --branch`, `git rev-parse HEAD`, and `git cat-file -t d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc` (expect `commit`). Compare the selected tip with the source anchor and the 8716 blob inventory before using prior verification. The runners archive those local Git objects. The stale worktree from this session is unsuitable for that preflight.

Use Python with `tarfile.extractall(filter=...)`, `hashlib.file_digest`, and assertions enabled, plus the Linux C compiler and development libraries for libcurl, SQLite, json-c, PulseAudio (including pulse-simple) and OpenSSL libcrypto. The fixture builds set private workspace and Diary roots. Use the original scripted IPv4 loopback fixture on 127.0.0.1, with at least one of 11435/11434 available. Keep room for the separately retained archives, binaries, logs and databases. Full sanitizer acceptance additionally requires working LeakSanitizer process inspection. V40's controlled SQLite cache test needs Linux page-residency and advisory eviction support on its disposable filesystem. For the later model replay, use the exact archived model tag (the selected `r2.h` names `llama3.1:8b`) and the installed immutable 64-hex digest served by the intended local Ollama instance. Check the actual archived tag and detector results before claiming evidence. These host capabilities were not exercised in this pass.

When the creator authorizes execution or runs it, choose `out` as a fresh absolute private directory outside the checkout, with empty ordinary and sanitizer subdirectories and parent paths free of symlinks. Preserve stdout, stderr, status and raw files. Begin with the existing command:

```bash
candidate=$(git rev-parse HEAD)
python3 tests/r2_cognitive_compatibility.py --candidate "$candidate" --native-owners --migration-closure --output-dir "$out/compat"
```

Then follow [Current Phase G closure sequence](PHASE_G_NATIVE_HANDOFF.md#current-phase-g-closure-sequence) for the separate G01 sanitizer result, the one shared pending leak-enabled run, prepared ordinary/sanitizer host, qualifying checkpoints and relocation, mixed adoption, 40 paired V40 trials, separate SQLite profile, and pinned inference with independent review. G04-A5's qualifying restored-cut conclusion depends on G07. Retain independent evidence from successful stages even if a later stage fails. Keep the physical installation, production stores, main and deferred work outside the acceptance run.

## Copyable continuation prompt

> Continue R2-3PO Phase G from [R2_PHASE_G_RETURN_HANDOFF.md](https://github.com/Xylin48/R2-3PO/blob/phase-g/migration-resource-evaluation-2026-12-13/docs/cognitive-integration/R2_PHASE_G_RETURN_HANDOFF.md) on `phase-g/migration-resource-evaluation-2026-12-13`. Read Audit 8717 and reconcile the actual branch tip with its verified pre-handoff checkpoint `f76f72ce662f2b334577bdd75aa6de0ebd1e24ef` and source anchor `cc70aff4733f31ca3194f7cc02c2c0b39bea3b0e`. Preserve established workbook scope and evidence. Resume the first unfinished original step, the clean disposable-checkout preflight and G01 combined compatibility sequence, with final executable acceptance under my authority. If newer commits or a concrete failure require source work, trace and fix that original requirement. Use `handoff.md` for the next outgoing Work Mode assignment when needed.
