#include <stdio.h>
#include "SpookyShell.h"

void holiday_spooky_banner(const char *version)
{
    printf(
        "\n"
        "                         \033[38;5;208m|\033[39m\n"
        "                       \033[38;5;208m(▲_▲)\033[39m\n"
        "                 \033[35m___\033[39m      |\n"
        "                \033[35m/\033[39m   \\____/\n"
        "               \033[35m/|\033[39m    |         /\\ /|\n"
        "              \033[35m/ |____|________/\033[39m  V |\n"
        "             \033[35m/\033[39m  /  \033[37m║\033[39m            o  \\\n"
        "            \033[35m/\033[39m  /   \033[37m╫\033[39m             \\  \\\n"
        "           \033[35m/\033[39m  /    \033[37m│\033[39m________      \\•_\\\n"
        "  +   +   /__/____/\033[37m│\033[39m        \\____/\n"
        "  |___|        |  |\033[37m▼\033[39m         /  |\n"
        "  |   |        |  \\         /   |\n"
        " _|___|_       |   \\       /    |\n"
        "    __        /__  /__    /__  /__\n"
        " __/  \\__\n"
        " --------\n"
        "\n"
        "\033[33m             SPOOKYSHELL\033[39m\n"
        "\033[33m                 R✦2\033[39m\n"
        "%s\n"
        "Type 'help' for commands. Normal text is sent directly to R2.\n\n",
        version);
}

const char *holiday_spooky_prompt(void)
{
    return "[SPOOKY] R2> ";
}
