#include <stdio.h>
#include "XmasShell.h"

void holiday_christmas_banner(const char *version)
{
    printf(
        "\n"
        "       ★\n"
        "      / \\\n"
        "     / \033[31m●\033[39m \\\n"
        "    / R✦2 \\\n"
        "   / \033[34m●\033[39m   \033[33m●\033[39m \\\n"
        "  /_________\\\n"
        "      |_|\n"
        "\n"
        "  XMAS SHELL\n"
        "    R2-3PO\n"
        "%s\n"
        "Type 'help' for commands. Normal text is sent directly to R2.\n\n",
        version);
}

const char *holiday_christmas_prompt(void)
{
    return "[XMAS 🎄︎] R2> ";
}
