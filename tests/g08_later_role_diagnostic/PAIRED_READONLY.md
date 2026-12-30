# Paired read-only role check on actual archived early and late cuts
2026-12-30. Scope: isolated role-identity predicate and nested catalogue hash only, using the exact original role header blob 572801b42acb9395d0fe5dffcb1b52c5e17b0c2f plus its measurement overlay. No scheduler, publication, ACK, real model, product changes or qualification.
Early archive 18241818890 SHA-256 0d7188f99dd40236600fef353820854d11b642ee3db97f7438438a03c6974086; late donor archive 18099864416 SHA-256 3833a968673282eba3589cc588b3c5218c6e454684583ad9e331aa46533b133a. CRC verified, actual manifests decoded; successful early cursor 3530, late cursor 9646. Both manifests have episodic catalogue 57bbb08e32db9c732a04f793d5b392a692d47632f557ab808843e51d2b842296 and knowledge catalogue 404d927ff32966602d65a0bc2ba329a2f2cc2b584ae5bc5d3477e922b09dfe0c. Episodic schema: 47 objects, total SQL length 19025; knowledge: 146 objects, SQL length 52364, both archives. DB bytes early episodic 1589248, late 4026368; early knowledge 704512, late 978944. Both roles in both archives returned integrity_check ok and zero FK violations. SQLite opened read-only, query_only, original FK and recursive-trigger flags. No SQL changes; original cursor/digest unchanged on every role read.
Harness role-catalog-paired.c, compile strict C11 O2 with instrumented role header and system SQLite/OpenSSL. Each role/mode: early/late/late/early, each sample 256 checks plus one excluded warm-up. Total measured 4096; no clock/drop errors. New-reservation timing is the predicate only, excludes BEGIN/ROLLBACK; connection remains open. Pinned-reservation timing within a single read transaction. Neither mode claims cold OS cache. Thread CPU nanoseconds:
| role | mode | early-1 | late-1 | late-2 | early-2 |
|---|---|---:|---:|---:|---:|
| episodic | new | 82253126 | 108688997 | 94986863 | 87602946 |
| episodic | pinned | 91793135 | 77832632 | 77942418 | 83048897 |
| knowledge | new | 188362173 | 191418044 | 195389730 | 193605996 |
| knowledge | pinned | 193576319 | 176360200 | 175691078 | 186979046 |

Nested catalogue thread CPU ns, same order:
| episodic new | 56768865 | 59545600 | 59729032 | 61740118 |
| episodic pinned | 64376395 | 54486251 | 53502953 | 56542088 |
| knowledge new | 162355914 | 162235458 | 173702050 | 172397590 |
| knowledge pinned | 173494953 | 163259631 | 156581782 | 164888841 |

Catalogue share of predicate CPU: knowledge 86.8–90.9% in pooled pairs; episodic 58.6–69.8%. Pooled means early/late in microseconds: episodic new 331.75/397.80, pinned 341.49/304.25; knowledge new 746.03/755.48, pinned 743.27/687.60. No consistent increase in per-check catalogue work with history growth. This does not establish a removable predicate or host bottleneck; actual call multiplicity and valid reservation boundaries matter.
Harness source SHA-256 ddcc08dd7dcad9dcf2ea376e5281110c1e99bd0191b4d215fca2c278609d165b, binary b09ee3c8af7511a539315f4a1fceece6cf04f0e5fb10a7f5c4078d2133f7ea7a, raw trace 1e5b19fb342ae85f0695640fc43a19533855396cde14a312b6819669507a376b, grouped JSON 0d396a34881ceda63b2ca93fe174a9cdb43352c824edb8528a87b8856bb9a5c2. Local raw evidence archive 0a0b79cfaac4e2f0518701f81e62df7d862ee55e8f8f66e28f9141207a1f9b4d, 97568 bytes; not uploaded to Git. Hosted ABBA exact original source diagnostic run 52851711495 still in progress when this independent record was prepared.
