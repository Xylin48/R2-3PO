#include <stdio.h>
#include "SpookyShell.h"

void holiday_spooky_banner(const char *version)
{
    printf(
        "\n"
        " .-=========-.\n"
        " | SPOOKYSHELL |\n"
        " '--- R2-3PO --'\n"
        "%s\n"
        "Type 'help' for commands. Normal text is sent directly to R2.\n\n",
        version);
}

const char *holiday_spooky_prompt(void)
{
    return "[SPOOKY] R2> ";
}
