# G08 same-write revision read component diagnosis

Original deferred control: `46eae71a4760a7daeb4e247af809fb5140ec6532`. Scope: not an integrated workload and not qualification.

Raw source artifact 17796595977 SHA-256 85c3ca7b97f6eb589bf5d937fe7683bd973749df13002cafd3ea9bec791c82d6 and hosted trace artifact 18222249299 SHA-256 dd1397738e524feb0d74c054bf2f99ea042052bfb0b53d542ad02259372a6176 were downloaded independently and passed ZIP CRC checks in this session. The latter contains all nine databases with integrity_check=ok and empty foreign_key_check. The event boundary is 43, canonical source head 3252. Use the original raw archive (the source snapshot is not synthesized). The archived episodic DB SHA-256 is 41769f3b235ff47df24739adf9c5db103b35a0ac3b252e927a89b6381ecdeb70.

From commit-io-readback.json, for each of the 241 commit groups in recorded order, query source projection_event_v1 between the group's first and last inclusive, order by sequence, and require exactly owner-probe and source-revision rows in that order. Decode the typed JSON after_row of the latter. All 241 were resolved; 37 distinct keys. The input keys.txt consists of uppercase generation hex, a space, decimal owner, a space, decimal native_id and newline, in original group order. SHA-256 0f31ddde2c3bc0ce446df65259438deed6ef04cf334d6b251773eabac4ff4427. The terminal snapshot's 170 revision records are all resolved. This reuses the actual original observation key sequence but operates on a terminal archived copy; it is not recreation of every historical cut.

The exact original helper headers were reconstructed from the archive's base fc96ccb1736302296be85afd9fcac85218de81e8 with verified Git blob identities: r2_ci_revision.h 309504ca161040e9d3527f5e885df022f543124d, r2_ci_registry.h 0a2e2928f7baf1623617baf1d84fbc848625299f, r2_ci_resolve.h 9f069c6bc00ff879a580ba5ab20ab5eeaaa54716 (unchanged). No production edit. The original r2_ci_prepared_evidence_apply reads back the stored revision with r2_ci_revision_store_tx, then a layout binding check and witness_after (read only), then calls r2_ci_registry_dependency_tx, which reads the same revision again. A scope-limited variant calls r2_ci_registry_dependency_read_tx(db,&receipt,NULL,&receipt), borrowing the validated revision only inside the same still-owned write transaction; owner is freshly reread. A competing owner status or generation must still invalidate it. Do not borrow the earlier owner across the revision write, because legitimate trigger effects may change the owner. Do not reuse the revision across any write, release, native access, or other connection. Keep every original witness, guard, delivery, projection, ACK and durability requirement.

The experiment uses the exact original registry/revision helpers on an isolated copy of the authentic terminal episodic DB. Each arm opens one rollback-only write transaction and one open group, executes 241 typed original registry and revision stores, then measures dependency validation alone and enclosing store scope. ABBA repeated four times, 8 arms per mode per executable. SQL tracing counts only exact revision SELECT statements inside the dependency check. Same cloned seed, same order, unchanged SQLite journal/sync policy, no COMMIT or publication in this component test. A preliminary harness attempt failed because the original capture trigger required an open transaction group. Corrected the harness to open the real group and roll it back; did not disable or change the trigger. No source defect or ledger change.

Compile: cc -std=c11 -Wall -Wextra -Werror -O2 -I component -I base/source compare.c -o compare -lsqlite3 -lcrypto -lm. Sanitizer build: -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie instead of -O2; ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1. Both exited 0; no sanitizer finding. The DB hash above was identical before, between and after runs. Both variants resolved all 241 selected keys in every arm and rejected freshly modified unavailable owner and changed generation in separate rollback-only checks. Leak-enabled execution was requested and completed on this component, not the original host sanitizer matrix.

CSV fields: arm,reuse,dependency_revision_SELECT_count,dependency_ns,enclosing_store_scope_ns. 
Ordinary:
```csv
0,0,241,7827035,221543870
1,1,0,2047631,180265752
2,1,0,5309401,346662869
3,0,241,2331439,116144736
4,0,241,5218733,164542437
5,1,0,1127806,136948624
6,1,0,2257309,236385909
7,0,241,3927287,175538720
8,0,241,4775718,166599633
9,1,0,3692673,262834278
10,1,0,1345490,180206315
11,0,241,4745566,209114677
12,0,241,7381286,186861503
13,1,0,2583636,196184601
14,1,0,2425082,200584222
15,0,241,5339824,164812097
```
Sanitized:
```csv
0,0,241,13511598,912249840
1,1,0,7343389,597327377
2,1,0,4134244,449496252
3,0,241,7510783,515894132
4,0,241,7985229,408088548
5,1,0,4415713,418246299
6,1,0,5919602,476917768
7,0,241,10434972,442781373
8,0,241,8750345,371958638
9,1,0,2613766,397880966
10,1,0,2672245,443224323
11,0,241,8782530,562313858
12,0,241,8216516,409761480
13,1,0,4720034,465140830
14,1,0,2903246,397206888
15,0,241,7449189,431501121
```

Ordinary median dependency 4.9972255 -> 2.3411955 ms per 241 keys; enclosing store scope 171.0691765 -> 198.3844115 ms. Sanitized dependency 8.4834305 -> 4.2749785 ms; enclosing scope 437.141247 -> 446.3602875 ms. Each control mode made 1928 exact revision queries over eight arms; variant zero. This establishes an actual redundant same-transaction revision lookup and a small component saving, not material integrated improvement. No production patch, no full matrix qualification. The earlier direct-lineage duplicate read is not new: c9a76b80 already had the last-key cache, and 5bce5555 added the classification read reuse. The archived 51 classification rows all have evidence=root, including all 32 in the active window. Do not repeat those earlier experiments as new work.

SHA-256: compare.c a65937f7609073a9260d38d20ff0e1613a4f871ade11a974af4bd517820c82c9; ordinary.csv 6c075a1dd00b729c8567f685c38cfa252cbbb8712fe8c63325dbd2a363e6a495; sanitized.csv f37d865531259e459f8f958d258830bc5bf967d40b61c097e48a7fed35baa862; ordinary binary 30fceaffc4b2e6dc2fc74e041afe6f53999bcea382898e34500d8641d2bf4ae1; sanitized binary 49f37bd8e354e8abba1b411d4db939c9af95e6fd2de5b7ded425a6148f19ead7. Binaries were generated in the disposable local sandbox, not retained here. The code and raw timings are retained for reproduction.

Next: distinguish the major authenticated selection-check costs (workspace binding, review/attention and scope/gap/root/rank checks) and maintenance/historical owners; preserve native read and postcheck separation. The source-only archive workflow is transport, not acceptance and not an original workload.
