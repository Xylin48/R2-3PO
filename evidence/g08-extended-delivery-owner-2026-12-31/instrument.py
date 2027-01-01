"""Insert timing only in a disposable copy of the authenticated source."""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
scopes = {
    "r2_ci_prepared_scheduler.h": ["r2_ci_prepared_scheduler_extended"],
    "r2_ci_prepared_reasoning_visit.h": ["r2_ci_prepared_reason_visit_excluding"],
    "r2_ci_prepared_extended_transfer.h": [
        "r2_ci_prepared_extended_read_witness", "r2_ci_prepared_extended_copy_callback",
    ],
    "r2_ci_prepared_write.h": ["r2_ci_prepared_write_current_proof"],
    "r2_ci_extended_stage.h": ["r2_ci_stage_append_expected_named_tx",
                               "r2_ci_stage_verify_durable_named_tx"],
    "r2_ci_prepared_extended_lane.h": [
        "r2_ci_prepared_extended_fresh_step", "r2_ci_prepared_extended_advance_callback",
        "r2_ci_prepared_extended_publish_callback", "r2_ci_prepared_extended_dispose",
    ],
    "r2_ci_prepared_extended_fresh.h": [
        "r2_ci_prepared_extended_observe", "r2_ci_prepared_extended_epochs_tx",
    ],
    "r2_ci_prepared_reasoning_ack.h": ["r2_ci_prepared_reasoning_ack_current"],
    "r2_ci_extended_transfer.h": ["r2_ci_extended_publish_owned_tx"],
    "r2_ci_prepared_cut.h": ["r2_ci_prepared_current_proof_tx"],
}
for file, functions in scopes.items():
    path = root / file
    source = path.read_text()
    first_include = source.index("#include")
    source = source[:first_include] + '#include "g08_owner_clock.h"\n' + source[first_include:]
    for fn in functions:
        pattern = rf"(?m)^(static inline [^\n]*\b{fn}\([^{{;]*?\)\s*\{{)"
        entry = "1" if fn == "r2_ci_prepared_scheduler_extended" else "0"
        source, matches = re.subn(pattern, rf"\1\n    G08_SCOPE({entry});", source)
        if matches != 1:
            raise ValueError(f"{file}: {fn}, found {matches} definitions")
    if file == "r2_ci_prepared_write.h":
        for db in ("source", "target"):
            old = f'sqlite3_exec({db},"BEGIN IMMEDIATE;",NULL,NULL,NULL)'
            assert source.count(old) == 1, (file, old)
            source = source.replace(old, f'g08_sql({db}, "BEGIN IMMEDIATE;", "writer-{db}-reserve")')
        old = 'sqlite3_exec(target,"COMMIT;",NULL,NULL,NULL)'
        assert source.count(old) == 1
        source = source.replace(old, 'g08_sql(target, "COMMIT;", "writer-target-commit")')
    if file == "r2_ci_prepared_scheduler.h":
        marker = "    out->semantic=n;"
        offset = source.index(marker)
        source = (source[:offset] +
                  "    g08_trace.semantic=n;\n    g08_trace.receipt=out->receipt;\n"
                  "    g08_trace.resume_only=resume_only;\n" + source[offset:])
    path.write_text(source)

host = root / "tests/r2_ci_prepared_host_experiment.h"
source = host.read_text()
marker = "        h->steps++;"
assert source.count(marker) == 1
source = source.replace(marker, marker + r'''
        if (report.extended_progress)
            fprintf(stderr, "G08_ADMITTED %llu %u %d %d %lld %u\n",
                    (unsigned long long)h->steps, unit, (int)status,
                    report.extended_progress, (long long)report.receipt,
                    h->extended_slices_left);
''')
host.write_text(source)
