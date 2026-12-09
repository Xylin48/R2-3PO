# Holiday Shell modules

This directory is reserved for native holiday-specific shell implementations. The existing shell remains the coordinator and retains its public interfaces and behavior.

Planned layout: `holiday.c`, `holiday.h`, `XmasShell.c`, followed by independently developed holiday modules. These names are proposals, not implemented features.

First trace the existing Christmas behavior, assets, configuration, activation and cleanup paths. Extract it without changing observable behavior; update the build only when the extracted module is complete. Preserve existing installations, settings, ordinary shell operation and user control. Holiday presentation must not hardcode R2's learned preferences or emotional responses.

Christmas is now extracted from main (fbcbbaed937584bd7cf927a6bfefe8a0f29bc52f) into XmasShell.c and XmasShell.h. The existing shell selects it under unchanged conditions; Makefile includes the module. Source readback verifies banner and prompt preservation. Compilation and runtime acceptance remain pending. Halloween is now extracted into SpookyShell.c and SpookyShell.h with its existing banner, prompt, October activation and manual aliases unchanged. Other holiday modules remain planned.
