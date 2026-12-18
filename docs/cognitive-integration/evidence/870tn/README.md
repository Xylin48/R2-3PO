# Audit 870tn execution and source evidence

The [source trace](../../PHASE_G_EXECUTION_TRACE.md) starts at `c43cb5f84fe44c97534db009e19393527c79f5fe`. The extended-delivery correction and final fixture source are in `e898b510085b72d40c6399040c8e434af3779a41`. The formal gate and prerequisite counts are in the [acceptance ledger](../../PHASE_G_ACCEPTANCE_CLOSURE.md#audit-870tn--integrated-source-execution-and-prerequisite-reconciliation).

## Pending-format re-verification

[pending-format-evidence.tar.xz](pending-format-evidence.tar.xz) retains 20 ordinary and 20 ASan/UBSan case receipts and stopped databases, exact archive/build IDs, binary hashes and raw logs. These runs were started before the extended delivery correction. They used source-equivalent candidate `66532b28587d8d2309f4815de245e0471acebe47` and historical baseline `d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc`. Both candidate- and baseline-produced inputs passed five cuts in DELETE and WAL. A compile-dependency comparison found changed gap-readback code since the earlier scope and changed ordinary layout-receipt code. Earlier receipts remain retained. Sanitizer execution disabled leak detection. SHA-256 `8a747348210f5448daa348c4912a6aa0bada581c9a85764837fcab6b15424e34`.

## Extended delivery outage

[delivery-outage-evidence.tar.xz](delivery-outage-evidence.tar.xz) retains the baseline reproduction, initial corrected-run logs and binary hashes. The old three-file fixture expected no history change across an unavailable exact native read and aborted at that new assertion. The corrected source advances neither the owner history barrier on an unavailable probe nor the candidate history on an unavailable exact read. The actual one-file DELETE and WAL children passed both outages, publication refusal, subsequent exact publication, acknowledgement refusal, and restart in ordinary and ASan/UBSan. In the initial combined jobs the three-file fixture reached a different failure after its new outage checks passed. The existing changed-then-restored review case incremented the in-memory version and inserted a receipt without writing the thread. Its exact checkpoint readback correctly refused that state. The correction stages the two thread updates using the original owner inside the existing rollback transaction. Runtime checkpoint validation was preserved. SHA-256 `432cc31035e1bc157c6c4073a449b7d37068c4cd16a57c98f03191cae7fd9b37`.

[single-file-delivery-images.tar.xz](single-file-delivery-images.tar.xz) retains the stopped ordinary and ASan/UBSan one-file extended cases in both journal modes, plus the corresponding sealed source artifacts. SHA-256 `f126a0fefb3bf195db52c9d95a8aab4883cdbb3e93904c381f883b1c3112e487`.

[three-file-ordinary-rerun.tar.xz](three-file-ordinary-rerun.tar.xz) confirms that the final corrected ordinary owner fixture completed the full exercise, including publication, restart, revision-aware recall and the corrected checkpoint scenario. Exit 0. SHA-256 `fc5428146cb7a9a0973fa8817275842c861c386ee01ef9d5a172854938e2885e`.

[three-file-sanitizer-rerun.tar.xz](three-file-sanitizer-rerun.tar.xz) confirms the final corrected three-file fixture passed the same complete exercise under AddressSanitizer and UndefinedBehaviorSanitizer, with leak detection disabled. Exit 0. SHA-256 `f81829e321d393b5ef1682fb3c7a26b478d6ee93798deef6c8f6bb98e014ba75`.
