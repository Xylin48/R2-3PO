# Audit 870tl execution evidence

The original branch tip was `d7ff9d9cd263d58c61d90aac66a9e8924454ea79` with tree `8d9f42a04a63996a236c281f816735873772b40d`. The earlier G02 catalog and the G01 native migration and pending compatibility evidence are retained in [Audit 870tk](../870tk/README.md).

| Executed local revision | Published source-equivalent revision | Git tree |
|---|---|---|
| `0b0716d34780d800cedc11e354839db044a27068` | `4390d156461858dbae6df2eed1c55eca3bb9d387` | `22911ed88571d9af20eef4b44e4d1b2b7f9fd86b` |
| `91a0321942177bffba534ea973a5421199b21af6` | `2f0a47221d444dae8cd65638e79c5b8dae7872ad` | `e533b23b1c64b93d091599944763ca4955b7afdc` |
| `4717260` | `d3ad293191537ff32cf82d5fe1d3499ad2ca5a4d` | `0c89c2b62f0d73cf13f82657f3db26491ac991d9` |

## Native template and recovered publication

[native-template-and-fault-reproduction.tar.xz](native-template-and-fault-reproduction.tar.xz) contains the five native owner databases and marker from the original compile-disabled host, the verified template seal, the failed restored fault-chain receipts and database images, and the successful replay of the same stopped cut. It also retains the networking and LeakSanitizer probes. Archive SHA-256 `5a2aebb77a72ef970d389a5503059d46accb46e2b3e51611451e02b2c9ff115d`. Native-only seal SHA-256 `216891c31a7e269f5a156b29e709e4f49bd9b6034f27df62938ce976f6b5eb63`.

The original native reader refused the first read in a restored boundary-3 operation. In both builds this advanced the owner history barrier and made the accepted review temporarily ineligible, even after the same native records returned. The fix retries a transient unavailable probe or exact read before writing the delivery observation. Generation changes, missing rows and the general evidence observer retain their previous handling. The same DELETE-mode cut then produced wait, prefix, denied publication, denied acknowledgement and successful replay, in order. The refused publication produced zero results and the final replay retained exactly one. The acceptance driver now also checks that the unavailable read leaves the projected cut intact.

## Session capabilities

IPv4 and IPv6 socket creation failed with EPERM. The more specific Unix-socket check found that stream and datagram creation succeeded but bind failed with EPERM. The attached capability report supersedes the preliminary report about Unix-socket creation. The original IPv4 scripted fixture and Ollama API remained inaccessible. The separate leak-enabled process exited 1 with the LeakSanitizer process inspection failure. AddressSanitizer and UndefinedBehaviorSanitizer results are attributable to their individual run settings and receipts.

The matched reasoning owner suite calls the original parser and application entry points in-process with scripted decisions. Its initial strict build failed because the fixture omitted the header declaring the original formation parser. Including the existing header corrected that compilation failure. The separate full executable scripted workload still needs a supported loopback environment.

## Verified ordinary matrix, rollback and first regeneration rotation

- [ordinary-checkpoint-matrix.tar.xz](ordinary-checkpoint-matrix.tar.xz) retains the original 32/32 native-only initialized checkpoint, refusal and continuation cases with DELETE and WAL. Both journal modes reached the five-step boundary-3 fault chain, then replayed the same result exactly once. The archive holds the raw continuation receipts, cost measurements for the four boundaries in both journals, database images, source tree, compiler invocations and binary hashes. SHA-256 `6cb7b4257163c1c4deda2132c4ea3f3d28b7efc91d3cfbd5ca5fd458a6a2bc8b`.
- [ordinary-layout-rollback.tar.xz](ordinary-layout-rollback.tar.xz) retains both original disabled shell runs and both original restored three-role executions. The independently assembled one-file and four-role starting points retain byte-identical derived stores under the disabled build. The original restored build retained 129 exact native conversation records and the independently verified native shell memory ID in each case. It rebound the original three-role identity and regenerated the same native history. Native Life Log sequence numbers advanced with ordinary startup events, while original conversation event IDs, archive IDs, text and digest stayed exact. SHA-256 `5e57cadd806f6971e3f6f8d5c99072b0dc993c102a0b872bae9b15796d572483`.
- [regeneration-first-rotation.tar.xz](regeneration-first-rotation.tar.xz) contains one complete ordinary rotation across all layouts, the common seed and sealed/restored images, and the scoped sanitizer pass and timeout receipts. All ordinary trials in the first rotation individually matched the same 129 native turn identities and evidence digests, including the separate duplicate. First-rotation launch-to-completion measurements were 20.623 s (three-file), 396.396 s (four-role), and 205.410 s (one-file). The sanitizer three-file sample completed in 55.263 s with leak checking disabled. The four-role sanitizer trial exceeded the original progress timeout. These timings were observed while other verification jobs used the same host. SHA-256 `232dc7e3fef9be4e4c7af0f6ef32951514eabf95e7b34f665000148323d7135b`.

The full G07 acceptance template includes an original model-driven action plus a linked Diary entry. These native-only initialized images do not yet carry that workload, and the shell rollback verifies storage and native continuity separately from the model-dependent host comparison.

## Sanitizer checkpoint matrix and original projection recovery

[sanitizer-checkpoint-matrix.tar.xz](sanitizer-checkpoint-matrix.tar.xz) retains all 32/32 initialized native-only cases with AddressSanitizer and UndefinedBehaviorSanitizer, with leak detection disabled. Both journals reproduce the same 53-source extended delivery fault chain and exact result replay as the ordinary cases. The ordinary checkpoint wall times span 217.490–717.955 ms and independent restore times span 261.256–561.605 ms. The corresponding ASan/UBSan samples span 332.819–986.682 ms and 281.721–674.624 ms. The eight samples in each build include the original checkpoint/restore verifier and ran on the shared host. SHA-256 `4f40c73f5bbd140d4b86f752d0d2675b9677cab068fbe9ef48335418b4ef31f2`.

[projection-restart-cuts.tar.xz](projection-restart-cuts.tar.xz) retains the original ordinary and sanitizer host's recovery from a source-committed and a destination-committed projection. The starting cursor tuples (acknowledged, applied, head) were (0, 0, 2) and (0, 2, 2), respectively. In each run the host finished at an acknowledged cursor of 10, retained exact native event IDs 33 and 34 as distinct anchors, and preserved one exact original destination receipt. This is an actual original-host storage recovery with deterministic delivery and verified native owners. The full scripted foreground replay and source-action conditions remain in the original prepared-host runner. The sanitizer build reused the identical compiler invocation with a longer deadline after its initial compiler timeout, and ran with leak checking disabled. SHA-256 `6ac08420947cc8920ec7f6fb00a1a16a54f9d1bfa0ee229e93d896cbb453c880`.

## Matched scripted reasoning and focused delivery regressions

[matched-reasoning-first-delete.tar.xz](matched-reasoning-first-delete.tar.xz) contains three completed original matched owner trials, one in each layout under DELETE journaling. Each completed all 83 planned phases, including 53 assessments, 27 synthesis pages and an explicit adoption, for 81 accepted scripted responses. The same verified native sources remained attributable through result delivery, recall, corrected evidence and a later contradictory experience with refused acknowledgement and subsequent recovery. The archive includes the exact per-phase outputs and resource receipts, stopped trial databases, correction forks, seed seal, and the initially failed parser build log. SHA-256 `3123f9b3a85c5fca420031b73000607dc51bdec253d559df4e9d6b7eacbeb0ad`. This is the original in-process scripted owner route. The full-host mixed and real-model measures have their own required runs.

[prepared-delivery-regressions.tar.xz](prepared-delivery-regressions.tar.xz) retains four ordinary registered passes, three sanitizer registered passes, the sanitizer seed deadline failure, and the successful original 22/22 extended delivery retry using the already verified sanitizer checkpoint binaries. All sanitizer results here used disabled leak detection. SHA-256 `2b355af780d9a14f9c5f9cd4e5d98f85895ae898806c98842786385b27e3c981`.

## Remaining independent durable handoff receipts

[remaining-durable-handoff-receipts.tar.xz](remaining-durable-handoff-receipts.tar.xz) retains exact build inputs and original named owner verdicts. The prepared sanitizer runs completed 58 turn admission, 74 turn feed, 50 consolidation ACK, 40 workspace delivery, 78 formation, 12 classification, 106 reasoning ACK and 108 knowledge delivery checks. Earlier qualifying ordinary receipts are retained. Current ordinary consolidation and classification passed. The original three-file formation, ordinary knowledge and cumulative review fixtures each passed in both modes. The single-file driver again passed its independent DELETE/WAL owner sequences under ASan/UBSan. Leak checking was disabled in these sanitizer runs. SHA-256 `99b4ca3de9e4f722a401bafe6e70f1a00900d63a37b222c392b8ecc8663090a2`.

## Continuation after the original ordinary progress deadline

[regeneration-continued-inputs.tar.xz](regeneration-continued-inputs.tar.xz) retains the first ordinary timeout, the correction to the restart verifier, and the stopped four-role database that was independently checked after the interrupted parity comparison. Every exact native ID, revision, digest and finalized stage matched the first rotation. That stopped image provides a durable parity result. The timed sample requires its original sampled duration, which the verifier did not retain when it compared string JSON keys with integer SQLite keys. The continuation script now captures the full stopped receipt before comparing normalized keys and preserves all prior timed receipts. SHA-256 `768a082a1ca42388fe1d1e8d2077a5b4c2779334e7826bc27b8bfb4dc37da386`.

## First WAL repetition and second native-history rotation

[matched-reasoning-first-wal.tar.xz](matched-reasoning-first-wal.tar.xz) retains three more complete original matched scripted owner trials, with the same 83 planned phases and 81 accepted scripted responses per layout. This completes the first DELETE/WAL pair at 6/18 of the original repeated plan. The logical result, recall and later experience receipts matched the DELETE repetition. SHA-256 `7511b7405bd71608865f9f6b30ad48b8288086319d18e0110d6e4daeb9c51d9c`.

[regeneration-second-rotation.tar.xz](regeneration-second-rotation.tar.xz) holds the stopped four-role, one-file and three-file databases from the second timed rotation, along with all six per-trial receipts to this point. The repeat sampled 371.968 s, 81.989 s and 12.287 s in that order. Counts and exact event-stage identities matched the first rotation. The independent physical checkpoint and restore of the identical source took 47.351 ms and 139.010 ms, respectively. The per-layout file sizes were stable between both rotations. SHA-256 `9a710c2adcc66cd6da0cf04775f23d33a1b95a0bd3a868a5fa90efd2706083d3`.

## Completed original native-history regeneration

[regeneration-final-rotation.tar.xz](regeneration-final-rotation.tar.xz) retains the final exact three trials, copy receipts, executable build identities, stopped database images and complete nine-trial result. All nine passed on the same native source seal and matched the same 129 event IDs, revisions, digests and delivery stages. SHA-256 `830b03c8b2128ff99f049a35d80d458ecc7f8231072b569bd333ab9dd1f975b2`.

| Original executable layout | Launch to complete, three samples (s) | Median (s) | Stopped derived SQLite main files (bytes) |
|---|---:|---:|---:|
| Three-file | 20.623, 12.287, 237.369 | 20.623 | 1,155,072 |
| Four-role | 396.396, 371.968, 352.864 | 371.968 | 1,507,328 |
| One-file | 205.410, 81.989, 81.476 | 81.989 | 1,150,976 |

The third three-file sample retained the original deferred episode until the serialized scheduler retried it and completed all 129 acknowledgements. Its full elapsed time remains in the sample set. The independent checkpoint and restore on the verified common source took 47.351 and 139.010 ms. The measurements were sampled under shared Work mode load. The original controlled cold/warm V40 comparison is a separate prerequisite. The initial sanitizer sample and timeout remain in the first rotation archive.

[matched-reasoning-second-delete.tar.xz](matched-reasoning-second-delete.tar.xz) retains the second DELETE repetition and its three completed original matched cases and correction forks. That brings the completed original scripted owner plan to 9/18 when combined with the first DELETE and WAL receipts. SHA-256 `38c3feb2b0490db21ca5f4f1cae27e6902810b2d5819654cabc195c03a2556be`.
