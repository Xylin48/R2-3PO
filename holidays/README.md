# Holiday Shell modules

This directory is reserved for native holiday-specific shell implementations. The existing shell remains the coordinator and retains its public interfaces and behavior.

Planned layout: `holiday.c`, `holiday.h`, `XmasShell.c`, followed by independently developed holiday modules. These names are proposals, not implemented features.

First trace the existing Christmas behavior, assets, configuration, activation and cleanup paths. Extract it without changing observable behavior; update the build only when the extracted module is complete. Preserve existing installations, settings, ordinary shell operation and user control. Holiday presentation must not hardcode R2's learned preferences or emotional responses.

Christmas is now extracted from main (fbcbbaed937584bd7cf927a6bfefe8a0f29bc52f) into XmasShell.c and XmasShell.h. The existing shell selects it under unchanged conditions; Makefile includes the module. Source readback verifies banner and prompt preservation. Compilation and runtime acceptance remain pending. Halloween is now extracted into SpookyShell.c and SpookyShell.h with its existing banner, prompt, October activation and manual aliases unchanged. Other holiday modules remain planned.

## Integration verification — 9 December 2026

The interactive launcher previously omitted the two new C files despite their presence in Makefile. That would leave the shell's four holiday functions unresolved during linking. The normal launcher now checks both headers and sources before compilation, links both modules, and reports them in its source inventory. The service and offline conversation integration fixtures share the updated source list. All 25 explicit workflow commands linking shell.c now link both holiday implementations. The existing seasonal source contract and build-configuration source list reflect the extracted design.

Direct verification (not a CI result): GCC 14.2.0 compiled the actual two holiday modules with an isolated extraction of the shell's selector, banner, and prompt functions. All 26 cases passed under -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -no-pie and ASAN_OPTIONS=detect_leaks=1. Coverage: every calendar month, six seasonal aliases with mixed case, classic override, empty/unknown override, both clock-failure paths, override despite clock failure, classic and seasonal prompts, banner text, version propagation and representative ANSI/Unicode art. The selector uses the existing R2 clock semantics; the fixture substitutes a deterministic month, not a live libfaketime process.

Local module Git blob hashes matched the branch: XmasShell.c a63195363f97ae1d5ca8aad244e5088c62eb7c0d, XmasShell.h d21c0eae64227ec070d039130d25aadfc269e09e, SpookyShell.c a93c363224008c7db19e1377cf34b2d145838036, SpookyShell.h 8643f02e9ce6cbaaaeb4d654eea768a42da57401. Committed fixture tests/holiday_shell_runtime.py matches the executed blob c38c144af604d020459650ac33764ea1e57cef3d. The shell presentation section was transcribed from branch source, with the whole shell.c unchanged at blob 0d479bc34b46cf537ba4c4a90fe1e6027f81a4db.

Branch readback confirmed Makefile, interactive launcher and the service/offline fixture use the same 20 ordered C sources. All 26 Makefile headers and all 20 sources appear in the launcher preflight. Main's three outstanding commits affect only shell banner/prompt presentation; the branch preserves the seasonal selector exactly and retains the independently approved R✦2 artwork. This is source-content reconciliation, not a merge of main's Git ancestry. No core, model, database schema or cognitive headers changed in this build-path repair.

Full executable compilation, existing full-system fixtures, libfaketime integration, terminal font/rendering, legacy installation, and actual R2 hardware are still unverified. Direct clone is blocked by DNS in the isolated execution environment; GitHub file access works through the canonical Xylin48/R2-3PO repository. Do not interpret the isolated presentation fixture as a production deployment result.
