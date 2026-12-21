# R2-3PO Phase G return handoff

Repository `Xylin48/R2-3PO` on `phase-g/migration-resource-evaluation-2026-12-13`. Latest verified implementation and pre-documentation HEAD `5e79b87a123b7b318a76b2a200046203e8932a8a`. The child commit carrying this brief is the documentation checkpoint. No unpublished repair draft. Source repair ledger **26/28 (92.86%)**. E001 and C021 remain active.

## Next source operation

**E001.** Compare the pre-DML exact claim checks in `r2_ci_prepared_job_release`, `r2_ci_prepared_job_dispose` and `r2_ci_prepared_consolidation_ack` with `r2_ci_prepared_job_claim`. The latter already preserves its independently checked queue FK witness on one exact readable selection mismatch and clean rollback. Establish a supported competing owner from the actual bound host before changing the other paths, then trace whether a same input with a changed claim/attempt can be distinguished from malformed identity or incompatible receipt. Preserve the original public disposition, claim owner, exact receipt, role and source/queue transaction fences. Check the other prepared workspace consumers for warm proofs discarded on ordinary no-write paths. An independently authenticated initial snapshot, changed-version/malformed recovery, and selected historical work still require their original checks.

**C021.** The fixed 4 KiB measurement supports both native UTF-16 byte orders and ordinary scalar values. Unsupported physical layouts, missing serialized values, invalid/trailing surrogate units, odd byte lengths, embedded NUL, U+FEFF, noncharacters, unisolated reads and unavailable incremental APIs retain exact SQLite conversion. A selected oversized fallback may still materialize or convert the whole value before refusal. Complete the compatibility source trace only where an exact portable byte-cost proof exists. Original executable acceptance remains with the owner and requires installed-version and schema behavior, exact UTF-8 output and oversize/cursor parity, native access/query plans, owner latency and engine working set. No engine-wide bound is established.

## Verified implementation commits

- `22cefc8d2d40209b91b9d18875acb1690a124a46` narrows the pending-receipt lookup using the existing reasoning initializer, thread/ID index and exact thread check. Interleaved unrelated pending rows remain possible. The same commit adds incremental UTF-16 ASCII measurement.
- `03f14f9282fbd40c339d1b7bfa44fedbae6640f0` reuses the exact warm workspace thread-target witness on guarded no-write visits. Changed alternate schema still gets the target scan, with FK checks independent.
- `53d27b663f9caf4f65d870f1c065dd027c2a6525` reuses the exact applied-group authentication for a direct source ACK, with cursor and head readback.
- `a02287c394cc144f348fcc3eaafff4bd559ba146` extends C021's fixed-buffer measurement to ordinary scalar UTF-16, validates the full input and keeps admitted payload output with SQLite.
- `e2661949aa1c05b5775f1a41e56880ad102ecb63` passes the proven width into selected restart backlog verifications.
- `5e79b87a123b7b318a76b2a200046203e8932a8a` carries the span-width witness through current prepared open, guaranteed span-preserving staging/preview and final ACK. Authorized typed span replacement, missing witness or uncertain metadata retain full overlap.

The cumulative handoff and individual implementation entries contain modified functions, files and fixture-source coverage. The code and fixture sources were inspected, the branch and changed blobs verified, and the permanent book remained byte-identical. A fresh complete reread of older cumulative implementation records remains outstanding. No build, runtime database, query plan, benchmark, fixture, CI, deployment, or physical acceptance ran.

Continue on this Phase G branch after verifying the live tip. Read the permanent information book, cumulative handoff, current brief, error ledger, implementation history and original workbook. Record actual completion, exact revisions, any unpublished draft and the next source operation in both handoffs before ending each working turn. Preserve cumulative history and keep the permanent book exactly as it is.
