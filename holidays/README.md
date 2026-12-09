# Holiday Shell modules

This directory is reserved for native holiday-specific shell implementations. The existing shell remains the coordinator and retains its public interfaces and behavior.

Planned layout: `holiday.c`, `holiday.h`, `christmas.c`, followed by independently developed holiday modules. These names are proposals, not implemented features.

First trace the existing Christmas behavior, assets, configuration, activation and cleanup paths. Extract it without changing observable behavior; update the build only when the extracted module is complete. Preserve existing installations, settings, ordinary shell operation and user control. Holiday presentation must not hardcode R2's learned preferences or emotional responses.

No executable module has been added by this directory creation.
