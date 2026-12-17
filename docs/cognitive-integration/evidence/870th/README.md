# Audit 870th — Reality named-location replay across actual Life Log transaction boundary

Candidate: 1c236043252d05b3c6ccd7d96ff68f430cd91196.
Reality.c blob 204e231e2820d22313ad2ae742114d48e08fe2c8; Log.c blob 65c7ef7cef875d67903c58cb576b0588d9373d80; Log.h blob e75979c25264d9468333a4f659f496afd9f65964.

This is a detached, two-owner persisted-location replay fixture, not a complete native initialization, full-host start, or acceptance seal. Original Reality replay, original Life Log transition staging, original Life Log event insertion, real SQLite transactions and exact selected owner DDL/seed are used. The harness sets up explicit disposable persisted inputs and connection globals; it does not execute original full initialization or foreground location staging. The unrelated Welcome Home memory callback is an abort-only linkage guard, never reached in the executed away/no-pending paths. No substituted successful owner callback.

## Recoverable artifacts
- raw-location-evidence.tar.gz (4769 bytes), Git blob f8130acd75c5b7e4f03421f898f224cd74a87d50, SHA256 447685685fcac34c01f545aa0dc56814db2c045d269203717294a88bb47122ce. Contains all four original logs and all eight final fixture database images, with original bytes, not SQL replacements.
- location-replay-harness.c.gz (1706 bytes), Git blob 961a10e0a0471383ad2b9f65fe1a8e9b4b282b65, SHA256 384cacf202d3c5286f0f24ff122b1853a5f63784caf44357fdee19bd7eaa012d. Decompressed harness SHA256 dbdc3de46545f4c27b128bb2be2765afdc66568025961534841f9fea9ffee474. The exact extracted original source is recoverable from the candidate tree using the ranges below; no need to rerun to recover final database bytes. Executables remain local, not stored as binary artifacts; their recorded hashes distinguish the original execution receipts.

| Include | Original path and inclusive lines | Bytes | FNV-1a32 | SHA256 |
|---|---|---:|---|---|
| elapsed.inc | Log.c 129–155 | 616 | c85b1ab6 | b7af0e124608723b2842fe130f5bf2d2bb05038c10cf93d610e0d1e1acea3180 |
| log_category.inc | Log.c 78–123 | 1601 | b2a2d256 | 5c6e5eb76ccb88a3812637f6a542d246289ba908f3c3f41012a240c5c523ba2a |
| log_enum.inc | Log.h 32–49 | 384 | 357f34e9 | eccdb24a9af39de74a0c11277c3152af91943118bbadcc9b6950e381d8b26bb0 |
| log_event.inc | Log.c 1135–1188 | 2332 | fefa8e1a | 1a4776da7119ae371ab315d93ef2bc2172edfb8cf9ab7f2f08f9ef8cd89c4fd5 |
| log_helpers.inc | Log.c 156–216 | 1854 | 41e50c82 | 89dade2071fa88ae0c7d6c61c1db28c8da4ceb735596f15148e3ab162a68313e |
| log_loc.inc | Log.c 3066–3171 | 4608 | 358c827b | e9de25802197f646758c06dcaa1eb98722282980389413fde7e5a76b8912b1fb |
| log_loc_schema.inc | Log.c 594–601 | 351 | b6b88159 | b207f7c2d92909d646d62bab7a3e6a2eb92cf408979f8b0dcf844476877365ab |
| log_schema.inc | Log.c 543–569 | 1044 | faa6dd23 | 46e7c9cd37c9ed4f766326f1d2646b5872ee9703f070030d4499526fa7b75366 |
| log_seed.inc | Log.c 985–989 | 241 | ce32b3d9 | f1e04fc0e83807f6a0884d4c1dc709ee70aee2ddaca5609476fa194fdbcaa269 |
| reality_helpers.inc | Reality.c 983–1014 | 1158 | 78f349e7 | 49e5de3fab2d5aa78c9a66f65044a6a8828b85b0c22050c429be3c14b3902bd2 |
| reality_loc.inc | Reality.c 3816–3913 | 3754 | b60d3747 | ec1561378ed7e915c6eb5e8c9f35838d35a143cff64f49ea2eb69c577b3cba1e |
| reality_schema.inc | Reality.c 3488–3489 | 266 | e1985d82 | 0dc7e7ff8424eae9b0ea13ed5536eb8201a2f7bfad99a558521feb3478c9a7c7 |

All twelve copied source slices matched independently calculated length and FNV from the repository before compilation. To recreate, use git show of the pinned candidate file, select the exact inclusive line range with its trailing newline, and validate SHA256 before compiling. Unzip the harness in a disposable directory. Do not run against production databases. Build command:
```sh
gcc -std=c11 -Wall -Wextra -Werror -g -UNDEBUG -DR2_INVENTORY_TEST_FAILURE_INJECTION harness.c -lsqlite3 -pthread -o ordinary
gcc -std=c11 -Wall -Wextra -Werror -g -UNDEBUG -DR2_INVENTORY_TEST_FAILURE_INJECTION -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie harness.c -lsqlite3 -pthread -o sanitized
for b in ordinary sanitized; do
  for m in DELETE WAL; do
    mkdir -p "$b-$m"
    ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ./"$b" "$b-$m/reality.db" "$b-$m/memory.db" "$m" >"$b-$m/run.log" 2>&1 || exit 1
  done
done
```
Use new empty directories for any explicitly justified rerun. GCC Debian 14.2.0-19, linked system libsqlite3. Four process exits 0, no sanitizer diagnostics, each seven assertion groups. Original failure injection after Life Log commit, reopen both stores and exactly-once receipt; original ABORT insertion refusal, IGNORE acknowledgement refusal with reopen, mismatch and embedded NUL refusal, empty delivery and integrity/FK checks. Final Life Log has two exact named events, no pending Reality delivery; no welcome memory path tested. Raw log SHA256 for each mode 585ffa7a7d8145a66251cb9df771917b83ed64a9f6bf5d1f30592abaa5ca7d23. Executable SHA256 ordinary cbd9b50585e4a172eb9b4e1726f4c7901ba344fb125c0bd1581fa5c6e85e9bcd; sanitized af378ad5e7b7ead2b58dd0793e46e71fb273c1972676d249b3868e77faca54e9.

| Run | memory.db SHA256 | reality.db SHA256 |
|---|---|---|
| ordinary-DELETE | 8ddbefedf4e837a5919c3af62ec7cbb71687580a81154bd9a8bed038ace1f016 | a7d04eacc4f18c6cd681a14ca6a95452f51b8e1911e19ecbff7a6f305901c9fb |
| ordinary-WAL | 48a221fdbd3ba4445cf9f6669b9519ed8dd8b8bc1d9e46f528e4734e534e7e15 | ad037614dd1eb230fe5d28ac04e762819f8ae1ce4803c33f8685157ff25bfb82 |
| sanitized-DELETE | c3d1d05d233aeaf6a1e84d952bc5d23cdf91dc4d1251f6fce33aa7cddd4c9b8a | a7d04eacc4f18c6cd681a14ca6a95452f51b8e1911e19ecbff7a6f305901c9fb |
| sanitized-WAL | 526ee8e4100ae8c2b1373ca963da5b70b52f6b95c8f3f1399f0529606940e3e2 | ad037614dd1eb230fe5d28ac04e762819f8ae1ce4803c33f8685157ff25bfb82 |

Scope remains G02-A3 partial. Full inventory recovery, actual return-home notification memory writer, original full Reality and Visual startup, archive publication/Log ACK, core reconciliation, integrated provisioning/witness, bound scheduler and seal remain. No production changes or acceptance promotion.
