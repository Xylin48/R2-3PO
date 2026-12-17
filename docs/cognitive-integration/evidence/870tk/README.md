# Audit 870tk Work mode evidence

Original executable source: `ac6aa7759c7dba6682092baed9ab5d4793121aaa`, tree `db7013c11e8c5d054bd7ae6acb5be161a6f13ad7`. Archived baseline: `d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc`, tree `0dec06b31f62958676dc847311ef8a5435414ecd`. The original C production sources remained byte-identical through the first acceptance fixture corrections. Both complete source trees were independently matched to their Git object IDs before execution.

| Work mode archive | Published commit with identical source tree | Git tree |
|---|---|---|
| `34c149d2182b0ffd2667929235dfce4bde89c827` | `fed39786729d12dcad4fae8b9e311e491a386e59` | `a939580d65d29a0ef1b38305e5febde4362fec7b` |
| `78ca49f30bbad427de5ebdfbda04b4f2e5c3c28b` | `606987af9535e441585185dd1764d2d98758fd64` | `e2a5bcada88f1241dbdfca0ad47bd6251ef32919` |
| `47ad0585cb57284d8ed0762bd2639e18d0aa376a` | `e01bbca9e2e71581550f2ec741af216eed35c8d8` | `b20e1fc0ca7813338a9a655e729cea5331bc44b8` |
| `d313f558b8aaab3a4e6082d0ef31e3490b913ee0` | `87d9b137b7cf2f42033671a85b61f7403597456f` | `f45544ac6a91d5e4a57262f0162f1c85d1eaf17f` |

The compiler was GCC 15.2.0. PulseAudio/libpulse-simple 17.0, SQLite 3.46.1, libcurl 8.18.0, OpenSSL 3.5.5 and json-c 0.18. The original compatibility runner retained four ordinary and four sanitizer build hashes. The session restricted TCP and Unix socket creation, including loopback. The already-installed original PulseAudio toolchain required no repairs.

## G02 native catalog

[native-g02-evidence.tar.xz](native-g02-evidence.tar.xz) contains the exact integrated startup executable, sealed initial and reconciled databases, both witnesses, native installation and reopen receipts, startup and ordinary shutdown logs, the inventory food input, the recovered image, and raw catalog reports. All records originated in a disposable installation. Stopped-state fixtures supplied pending inputs for cross-owner recovery. The actual native owners and callbacks produced and acknowledged the outputs.

- Executable SHA-256 `99f59955df4f60af90ed49477b814823b26ad1b169f3e9d7f1dfe504b90f9086`.
- Reconciled seal SHA-256 `574d76b734f4e5d36226e628d891f7a013a7892633d3acc4c2fc7c970602f422`.
- Retained archive SHA-256 `facf47483224dd001b75ade1ac5d9dc1411c85c855e4efc78d41451888e1b3b9`.
- The original topology report against the first integrated image exited 2 for the three explicit workspace indexes. With the source declarations corrected, the CLI against the reconciled snapshot exited 0. The final catalog includes original-runtime and application-boundary matches, all five complete native catalogs and all 102 derived table instances. Both initial and reconciled manifest identities were reverified after catalog readback.
- The archived fixture binary has its original disposable workspace path compiled in. Inspect or rebuild from source for a new path.

Reproduce the current catalog after extracting the archive to a private directory, from a checkout at or after commit `606987af9535e441585185dd1764d2d98758fd64`.

```sh
python3 -B tests/r2_cognitive_topology_report.py \
  --snapshot "$extract/startup/reconciled/initialized-catalog-sealed" \
  --compare-original-runtime --source-root "$PWD" --include-native
```

## Migration and delivery

[ordinary-migration-evidence.tar.xz](ordinary-migration-evidence.tar.xz) retains the actual five fresh installations and three partial startup prefixes, the 30 native refusal cases, the original empty native-bound regeneration initialization, and the 20 cross-revision pending cases (candidate/baseline sources, DELETE/WAL, five boundaries). The installation starts and prefixes are model-independent. SHA-256 `5082b17d1f50d3f4d56880ddf1a62b526b1b96a3959aa2da629197f8ab8786eb`.

[matched-layout-evidence.tar.xz](matched-layout-evidence.tar.xz) contains the complete original G11 delivery report and process verdict, with 36/36 component trials and separate physical backup, restore and byte measurements. The driver archives its exact checkout and records the Work mode commit in JSON. SHA-256 `b2af304699aff32bd997949836b8a9ab6c9c410edcdaac1b8eb10c0df835bbae`.

[ordinary-continuity-evidence.tar.xz](ordinary-continuity-evidence.tar.xz) retains eight original model-independent legacy upgrade/rollback starts and 24 derived refusal/restart pairs. Actual native shell memory IDs across refusal and restore are in the receipts. SHA-256 `c781e53c3582a28d52a192822cb780077bbc325430f95f131d6b82175c8aa53b`.

[owner-recovery-evidence.tar.xz](owner-recovery-evidence.tar.xz) retains the original single-file ordinary database cases, owner runner logs, the five catalog/runner regression logs and the original failure signatures. It also includes five ASan/UBSan passes with `LSAN_OPTIONS=detect_leaks=0`. This environment could not run the leak scanner, as recorded in the original sanitizer logs. SHA-256 `cb018c4edeb12c8cc727c3e098af286aca4c7b86ca6f50f1ce24a1240258428e`.

The model fixture expected permitted loopback networking. Pinned real model tags in the original source are `llama3.1:8b` and `qwen3-vl:4b-instruct-q4_K_M`. The session could neither attach to the local Ollama API nor verify the selected real-model digests. [Acceptance closure ledger](../../PHASE_G_ACCEPTANCE_CLOSURE.md).

## Follow-through builds and startup

Work mode correction `3094ac954211256ac6f7a8d3a0ca6e543f91cf41` is published as `24ef31d4bda9a36e14a19939308fc9e4b434f263` with identical Git tree `1d701465d6d64f5ac1bee96ab4ef97025262c1de`.

[host-startup-and-capacity-evidence.tar.xz](host-startup-and-capacity-evidence.tar.xz) retains the strict build failure, default Makefile build hashes, corrected one-file, four-role and three-role startup and restart receipts, final G02 seal and catalog, two native restored starts, two original enabled ASan/UBSan starts and the full Log capacity receipts. The original five refusal boundaries passed in each mode. This archive records executed host startup, native owner readback and separately scoped capacity. The model-dependent foreground and original interruption matrix remain open. SHA-256 `2550deb70b68fcbbaad1372e959ef5b2ad71924b554d2d90f35e180a40921289`.


[pending-asan-ubsan-evidence.tar.xz](pending-asan-ubsan-evidence.tar.xz) contains the 20/20 cross-version pending pass with AddressSanitizer and UndefinedBehaviorSanitizer, including the exact archived baseline and candidate fixture hash receipts, database images and process logs. Leak detection was disabled after the original run could not attach the leak scanner. SHA-256 `5ff9f1e0a13b85f5175c8be5da10f341e1404bdcb4c7b0cf6d09dc80ed4c6d85`.
