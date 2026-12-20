# R2-3PO — Phase G return handoff (active unfinished work)

Date: December 20, 2026
Branch: `phase-g/migration-resource-evaluation-2026-12-13`
Last reviewed implementation: `4db33f0c0bb6a00aed7bac20b87f7063738b896a`.
Verified pre-checkpoint branch HEAD: `f3d100976839a4622a190c8f6fc359702230f57f`. Comparison from implementation shows only incoming and return handoff changes. This checkpoint changes only the return handoff; resolve the new HEAD from the branch, not from a self-referential hash.

## Exact resumption point

E030 is still open. The incoming handoff and permanent book were read completely, as was the complete 2025-line error ledger (truncated tool segment around line 350 was fetched separately). The live ledger blob is cc5f98b24f5dba68bd9a8558ca3dce6a2086d59b. Read the complete deployment guide docs/overnight-service.md. The prior full audit's workbook and source coverage are historical; this continuation has not yet reread the applicable original workbook sections or all relevant implementation history. Do that before modifying the candidate, and do not claim fresh full coverage of the workbook.

Verified the preserved unpublished E030 commit 0caa709c04c420338013408d7839b50877820eb6 and its three draft blobs:
- tools/r2_install_root_bootstrap.sh: 6a169c9a1beba9cbf3a69db3b51178be58b3a5d1 (778 line-split)
- tests/r2_overnight_service_smoke.py: 5316a2fb9763bd7704ab3c1cb9055358f4e7c1cf (656 line-split)
- tests/test_overnight_permission_checks.sh: 46c52a2aacb6aa1163b53676da949325e95e6d12 (65 line-split)

All three draft files were read completely, not executed. The draft remains off the active branch; no edits to it yet. Its exact unit-directory-entry capture, staged rename, model-server start before boot links, and deferred enablement design address the original Boolean conversion; the following newly traced problems must be addressed before closure:
1. cleanup_on_exit distinguishes backup availability using BACKUP_EXEC and -f, not independently retained prior-executable presence. If an originally present executable's backup disappears, it falls into the first-install removal path. Distinguish actual prior absence and lost backup; preserve candidate and retained unit backup on failed rollback instead of claiming restoration.
2. unit_stopped accepts unknown without proving the unit is absent; a stop/transport failure must not permit replacing the original executable/configuration while the candidate could still be running. Review exact systemctl state/return semantics, including first installation and a failed stop.
3. capture_unit_configuration checks WANTS_DIR only after opening child paths, accepts a symlinked directory and never establishes the parent ownership boundary. Establish trusted parent directories before artifact access, and avoid modifying external targets. Review explicit masks, aliases, generated/transient definitions and runtime links; do not silently override intentional unsupported states.
4. The isolated fixture extracts from cleanup_unit_staging through wait_for_core_ready, but its interrupted-executable scenario omits R2_BUILD_DIR and potentially newly used state variables; revise harness along with code. Additional fixture paths should exercise lost backup versus actual first installation, partial unit/link publication and failure to stop/reload. No fixture execution.
5. After final boot-link publication, readiness should still be tied to the same active invocation, not a restarted instance. Review actual original readiness contract and fixture before changing.
6. Review metadata/link preservation and exact restoration verification. Do not mutate unrelated links, external linked-unit contents, or the host model service. Do not change embedded privileged unit bodies or privilege boundary.

Exact next operation: fetch live bootstrap and original tests for full comparison against the saved draft, read applicable implementation history/workbook and deployment signoff guide, then correct the above in the draft and manually retrace every cleanup path. Preserve edits as a new recoverable unpublished draft until reviewed, then commit source with ledger/log, and reconcile immutable documentation pin in a subsequent commit if needed. Existing trusted installation pin remains unchanged and no privileged installation is authorized.

## Counts and other work

Incoming repair series baseline: 12 (7 confirmed, 5 conditional). Earlier removals E049/E034/E041, new E050; no removals/additions in this continuation yet. Current outstanding 5 confirmed + 5 conditional = 10. Closed 3/12 = 25%; net reduction 2/12 = 16.67%. Longer 26-entry series: 18 removed and 2 added. Confirmed E001, E020 partial, E030, E040 partial, E050. Conditional C010, C011, C012, C014, C021. Next unused IDs E051/C028, subject to live reconciliation. Do not count historic headings as active entries. E030 subfindings above are within the existing E030 repair, not additional independent ledger entries.

After E030, E050: trace Reality meal transaction, experience identity, exact original time and enjoyment evidence; Reward apply/reconnect and Addiction record/upsert/status; independent idempotent owner delivery and ACK, preserve later enjoyment ratings and original-time reward decay. No edits yet. E020 explicit visual admission, E040 configuration-sensitive formation admission, E001 exact bounded proof and five conditional issues remain untouched in this continuation; incoming handoff section 5 retains exact scope.

## Protection and verification boundary

Permanent book blob 26bf4de198326f798e39031d491e1e9ea0bde857; incoming handoff blob 0435918d76bdb8be162cff67b6c3e6fac36512a9. Neither modified. Implementation log unchanged. No build, fixture execution, systemd action, database action, inference, deployment or physical acceptance. No source or error ledger edits yet. This is an intermediate checkpoint, not repair completion. Maintain this return handoff cumulatively and verify each commit before ending a working turn.
