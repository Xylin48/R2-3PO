# C021 native Life Log owner verification

Baseline branch revision: `772abbed4c55a99f2012d3f3b34508991a19111a`.
Repaired evidence reader blob: `31ef795c341ffeddd6585af6b769554fb3382a56`.
Final evidence-budget fixture blob: `2b08c433afc8cd00a38a4f8970e6293ee1a292fb`.
The complete native fixture compiler include closure was checked against the branch
tree; no detached workspace header was required by either native fixture. The
connected Git provider supplied source whose direct Git checkout was unavailable
to the executor. Native observations used private databases and the original
fixture recipe with its documented observation flags.

[Baseline log](baseline-owner.log) · [Repaired log](repaired-owner.log) ·
[Matched visits](comparison.csv) · [Build and dependency identities](identity.json) ·
[Fixture logs](fixture-regressions.log)

The unchanged native capacity runner passed on both revisions, with actual
SQLITE_FULL at all five original boundaries. The original evidence-budget
fixture passed on the baseline. The final fixture passed in ordinary and
ASan/UBSan builds, with an unrecognized source ID forced at link time, and
with the incremental path compiled out. LeakSanitizer could not inspect
threads in this executor. ASan/UBSan passes used `detect_leaks=0`.

The unchanged owner observation ran 12 encoding/size/NUL combinations per
revision. Each executed oversized-first, affordable-prefix and tail visits,
verified original archive bytes after measurement and reproduced the same
12 query-plan sets and 36 status/count/cursor/oversize receipts. The budget
fixture also covers duplicate joined IDs, logical defaults, malformed UTF-16
against SQLite's own conversion, and borrowed and owned transaction cleanup.

For 64 MiB UTF-16 with trailing NUL, the oversized-first lock on the installed
SQLite build fell from 478–508 ms to 0.51–0.52 ms in these individual runs.
Additional SQLite allocation high-water fell from 402,946,904 to 39,584
bytes and cache misses fell from 32,810 to 10 in both byte orders. The raw
owner logs capture allocation, cache and query counts for every visit. The
same records were verified against complete native payload readback. Timings
are post-seed observations. OS cache conditions and cross-host latency
distributions were outside this measurement.

The bound uses the SQLite 3.37.2 and 3.46.1 native conversion loops, including
both invalid-UTF branches, and the measured Ubuntu 3.46.1 source identity.
Each loop emits at least one byte per complete unit, with four bytes emitted
for the two-unit cases. The check also allows for a discarded leading BOM and
one trailing partial unit. It uses that bound only to prove an existing
refusal and, when required, rule out an exact 17-byte turn tag. Near-budget
text retains exact conversion, and admitted rows still use their original
SQLite readback. Unrecognized converters, unsupported storage layouts and
unisolated reads retain their existing compatibility routes. The evidence
does not certify arbitrary custom converters or the separate G08/G11
full-host acceptance workload.
