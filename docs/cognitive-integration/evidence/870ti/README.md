# Audit 870ti — actual inventory transfer recovery across Reality, Fridge, and Life Log

Candidate 4b7debe2777d544b8f556d915cf1038a218b6440. Reality.c 204e231e2820d22313ad2ae742114d48e08fe2c8; Log.c 65c7ef7cef875d67903c58cb576b0588d9373d80; Log.h e75979c25264d9468333a4f659f496afd9f65964. No production source changed.

Detached fixture with original inventory_transfer_recover and both restore paths, real SQLite transactions, original filesystem mirror writers/removers, original factual log bridge and actual Life Log event insertion. Selected original DDL, explicit persisted pre-transfer snapshot and modified state; connection globals initialized by harness, not full startup. Uncalled ordinary-memory, diary and sensory-index dependencies are abort-only guards, never successful substitutes. Existing six Life Log includes from 870th reused without re-executing its location tests. Compile-only unused helper warning suppressed; all other warnings errors.

## Raw artifacts

- raw-inventory-evidence.tar.xz, 4292 bytes, Git blob 9ad43b5f18d3106b930075e6ba6ff92d865ed68e, SHA256 42b33670dd83b5922b230cc4d1e681de50c1cb1d2e72f6f6b368328d4d5acd88. Includes 12 exact final SQLite images, four process logs, four original factual logs (20 files).
- inventory-harness.c.gz, 2631 bytes, Git blob 5fdb8aebfd2394060e71111f2671ff0fa7bad6b6, SHA256 3f6dc892c237c982aa011e4203b18f596c69835dc2ed0517aa5fcc381a589539; decompressed harness SHA256 7a33b255bd181825fd1faa44b623dd8aad301e9b0989873e8393c24257efd332.
- Ordinary executable SHA256 3417b835a82c75d13e0f8df135be7d4b2c2e37f1110ae5e7a9e84d34cb23899c; sanitized fd7b3c0cbf626a72ea3b350fdd4529b8c079d3921e5d934dc5c8080544b54889. Executables themselves local only.

## Exact includes

| Include | Path / inclusive lines | Bytes | FNV-1a32 | SHA256 |
|---|---|---:|---|---|
| max.inc | Reality.c 31–31 | 30 | 6be92111 | a62d84691cbd69f9d8f5d69748e76c7fb29620571f07e11c9f35089ffa05d77d |
| dir.inc | Reality.c 75–98 | 728 | 66a4955b | d8dadd1c1e000b30bb05560152895dac5b5c4a4bef0039a7441eed1435c85f10 |
| bridge.inc | Reality.c 909–979 | 2721 | ff68ffee | 452ef96264aabfab3a75d1d3bc03d95c5a0aca4b7ef2b7ce130107cf01d07b86 |
| room_mirror.inc | Reality.c 1059–1210 | 5915 | 54b97c4f | 13480877751dc8a27caadbb283bd0f68b36c48b42c473384645e25ad77dc6f97 |
| fridge_mirror.inc | Reality.c 1574–1610 | 1664 | 5e4a6138 | f9610d1def2b0412254ed7561264b6fefa887c3682f3c1c627f2b039a35d2335 |
| fridge_column.inc | Reality.c 1729–1745 | 554 | 36750185 | 6e9c3740ef975e1db9afbef93ab3733b0ee33a17d9cb8102705549cf41c478a9 |
| fridge_insert.inc | Reality.c 2013–2089 | 3840 | 8cbc42af | 6bdcd329a948225d2a4803146dc62a48a4853a2f04945c0b4b0a51db9d276e81 |
| snapshot.inc | Reality.c 2205–2275 | 2407 | 24fcdf5f | 4088ac8c99fdc202d77f44bb0e9bdea12eb361d4c1f5838cca436c838484cdec |
| clear.inc | Reality.c 2473–2485 | 618 | 2d361508 | fdfb08438e938e6e734e91e371d458f450fa4398b187c2201898b01082f9672d |
| recovery.inc | Reality.c 2498–2754 | 14347 | a24f47c5 | 3f07e73334c225b1a50fb33b7bb201748abdf165f39ca9eedf01daa43fb52e5d |
| reality_schema.inc | Reality.c 3488–3503 | 4654 | ad5e55ef | c399a9645a9f5e7c243bc3731874e85e6f42800a282f7e956eb1ee2efc3610f3 |
| container_schema.inc | Reality.c 3509–3525 | 1968 | 5aa7b981 | 0618ae5884ca06451f8baed5ac76385aad99af7ad018be750a848dca44098414 |
| fridge_schema.inc | Reality.c 1891–1892 | 391 | b4eb2125 | 4099c9c9ee18d01955741dbfd7cd6e2fa9d3524bc5d88ad1fce857b2fd4a23a5 |
| log_ready.inc | Log.c 1120–1129 | 193 | 60d40596 | 010e65d8d85c1101fa26e3edc82e727b279e52c96679e86e063524244d155e7f |
| log_public_event.inc | Log.c 1189–1218 | 1132 | a8b91837 | 108c18c3efde3d781724382e802892dc3c1bb9c7b022ce743228d48a33671f6f |
| log_bridge.inc | Log.c 1570–1633 | 2112 | 0285514b | 82087d3b90bfbfeb23146f965e72e5ae67af8d7f73d7fafa3ba0da1c3af2d93e |
| elapsed.inc | Log.c 129–155 | 616 | c85b1ab6 | b7af0e124608723b2842fe130f5bf2d2bb05038c10cf93d610e0d1e1acea3180 |
| log_category.inc | Log.c 78–123 | 1601 | b2a2d256 | 5c6e5eb76ccb88a3812637f6a542d246289ba908f3c3f41012a240c5c523ba2a |
| log_enum.inc | Log.h 32–49 | 384 | 357f34e9 | eccdb24a9af39de74a0c11277c3152af91943118bbadcc9b6950e381d8b26bb0 |
| log_event.inc | Log.c 1135–1188 | 2332 | fefa8e1a | 1a4776da7119ae371ab315d93ef2bc2172edfb8cf9ab7f2f08f9ef8cd89c4fd5 |
| log_helpers.inc | Log.c 156–216 | 1854 | 41e50c82 | 89dade2071fa88ae0c7d6c61c1db28c8da4ceb735596f15148e3ab162a68313e |
| log_schema.inc | Log.c 543–569 | 1044 | faa6dd23 | 46e7c9cd37c9ed4f766326f1d2646b5872ee9703f070030d4499526fa7b75366 |

Sixteen new source extracts (43274 bytes total) matched independent repository byte counts and FNV before compilation; six original includes reused with same hashes as 870th. Extract exact inclusive lines plus trailing newline from pinned candidate. Unzip harness into disposable directory, never production.

```sh
gcc -std=c11 -Wall -Wextra -Werror -Wno-unused-function -g harness.c -lsqlite3 -pthread -o ordinary
gcc -std=c11 -Wall -Wextra -Werror -Wno-unused-function -g -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie harness.c -lsqlite3 -pthread -o sanitized
for b in ordinary sanitized; do
  for m in DELETE WAL; do
    mkdir "$b-$m"
    (cd "$b-$m" && ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 ../"$b" "$m" >run.log 2>&1) || exit 1
  done
done
```

Four processes exited zero, all seven assertion groups per process passed: empty journal; malformed quantity refused; both owner databases restored before refused journal clear; close/reopen retry, actual factual log and filesystem mirrors; committed cleanup without rollback or new event; absent prior owner rows/mirrors removed; all three integrity/FK checks. Interrupted eat snapshot includes simulated self-state and experience history rollback with unrelated rows preserved. Refused clear leaves persisted intent, no recovery log; successful retry emits one factual world event; repeated empty recovery emits none. Subsequent absent-side recovery emits its own second event. Original foreground transfer staging, crash before journal publication, complete startup, return-home memory and integrated acceptance remain unverified. Scope only G02-A3 partial. No extra acceptance credit for fixture assertions, no prior case rerun or source change. 
