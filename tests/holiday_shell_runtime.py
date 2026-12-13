#!/usr/bin/env python3
"""Compile the real shell presentation functions and both holiday modules in isolation."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "shell.c").read_text(encoding="utf-8")
start = source.index("static const char *shell_theme(void)\n{")
end = source.index("/* ============================================================", start)
presentation = source[start:end]

HARNESS = r'''
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "holidays/XmasShell.h"
#include "holidays/SpookyShell.h"
#define VERSION_STRING "R2-HOLIDAY-TEST"
#define SHELL_PROMPT "R2> "
static int month;
static time_t fixture_time(time_t *out) {
    time_t now = month == -1 ? (time_t)-1 : (time_t)100;
    if (out) *out = now;
    return now;
}
static struct tm *fixture_localtime(const time_t *now, struct tm *out) {
    (void)now;
    if (month == -2) return NULL;
    memset(out, 0, sizeof(*out));
    out->tm_mon = month;
    return out;
}
#define time fixture_time
#define localtime_r fixture_localtime
''' + presentation + r'''
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    month = atoi(argv[1]);
    puts(shell_theme());
    shell_banner();
    shell_prompt();
    return 0;
}
'''

PROMPTS = {"classic": "R2> ", "xmas": "[XMAS 🎄︎] R2> ", "spooky": "[SPOOKY] R2> "}
BANNERS = {"classic": "ROBOBOT3000", "xmas": "XMAS SHELL", "spooky": "SPOOKYSHELL"}

with tempfile.TemporaryDirectory(prefix="r2-holiday-") as tmp:
    harness = Path(tmp) / "fixture.c"
    binary = Path(tmp) / "fixture"
    harness.write_text(HARNESS, encoding="utf-8")
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT),
        *shlex.split(os.environ.get("R2_HOLIDAY_TEST_CFLAGS", "")),
        str(harness), str(ROOT / "holidays/XmasShell.c"),
        str(ROOT / "holidays/SpookyShell.c"), "-o", str(binary),
    ], check=True)
    cases = [(m, None, {9: "spooky", 11: "xmas"}.get(m, "classic")) for m in range(12)]
    cases += [(-1, None, "classic"), (-2, None, "classic"),
              (9, "", "spooky"), (11, "unknown", "xmas")]
    cases += [(9, name, "xmas") for name in ("xmas", "Christmas", "XMASSHELL")]
    cases += [(11, name, "spooky") for name in ("spooky", "Halloween", "SPOOKYSHELL")]
    cases += [(m, "CLASSIC", "classic") for m in (9, 11)]
    cases += [(-1, "xmas", "xmas"), (-2, "spooky", "spooky")]
    for month, override, expected in cases:
        env = os.environ.copy()
        env.pop("R2_SHELL_THEME", None)
        if override is not None:
            env["R2_SHELL_THEME"] = override
        result = subprocess.run([str(binary), str(month)], env=env,
                                capture_output=True, check=True)
        theme, banner_prompt = result.stdout.decode("utf-8").split("\n", 1)
        assert not result.stderr, result.stderr
        assert theme == expected, (month, override, theme)
        assert banner_prompt.endswith(PROMPTS[expected]), banner_prompt
        banner = banner_prompt[:-len(PROMPTS[expected])]
        assert BANNERS[expected] in banner, banner
        assert all(label not in banner for key, label in BANNERS.items() if key != expected), banner
        assert banner.count("R2-HOLIDAY-TEST") == 1, banner
        assert "Type 'help' for commands." in banner and "Normal text is sent directly to R2." in banner
        if expected == "xmas":
            assert "R✦2" in banner and "|_|" in banner and "\x1b[31m●\x1b[39m" in banner
        elif expected == "spooky":
            assert "R✦2" in banner and "\x1b[38;5;208m(▲_▲)\x1b[39m" in banner
        else:
            assert "\x1b" not in banner
    print(f"Holiday presentation fixture passed: {len(cases)} cases")
