"""Trace original selection-source dispatch and its owned proof scopes."""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
scopes = {
    "r2_ci_prepared_concept_selection.h": {
        "r2_ci_prepared_selection_step": 1, "r2_ci_prepared_selection_check": 0,
        "r2_ci_prepared_selection_check_read": 0,
    },
    "r2_ci_prepared_concept_refresh.h": {
        "r2_ci_prepared_concept_step": 0, "r2_ci_prepared_concept_feedback": 0,
    },
    "r2_ci_prepared_evidence.h": {
        "r2_ci_prepared_evidence_observe_proof_using": 0,
        "r2_ci_prepared_evidence_confirm_proof": 0,
    },
    "r2_ci_prepared_source.h": {"r2_ci_prepared_write_source_proof": 0},
    "r2_ci_prepared_delivery.h": {
        "r2_ci_prepared_project_next_proof": 0, "r2_ci_prepared_ack_next_proof": 0,
    },
    "r2_ci_registry.h": {"r2_ci_registry_prepare_using": 0},
    "r2_ci_revision.h": {"r2_ci_revision_prepare_using": 0},
}
for name, functions in scopes.items():
    path = root / name
    code = path.read_text()
    first = code.index("#include")
    code = code[:first] + '#include "g08_owner_clock.h"\n' + code[first:]
    for func, entry in functions.items():
        pat = rf"(?m)^(static inline [^\n]*\b{func}\([^{{;]*?\)\s*\{{)"
        code, count = re.subn(pat, rf"\1\n    G08_SCOPE({entry});", code)
        assert count == 1, (name, func, count)
    path.write_text(code)

p = root / "r2_ci_prepared_recurrent.h"
code = p.read_text()
marker = "        out->concept=r2_ci_prepared_selection_step(p,s->quota,v,read,native,1,yield,yield_ctx);"
assert code.count(marker) == 1
code = code.replace(marker, r'''
        const size_t before_refresh=v->refresh.next;
        const unsigned long long start_refresh=g08_clock(CLOCK_MONOTONIC);
''' + marker + r'''
        fprintf(stderr,"G08_REFRESH %llu %lld %lld %zu %zu %zu %d %d %d\n",
            start_refresh,(long long)v->thread,(long long)v->version,
            before_refresh,v->refresh.next,v->refresh.sources.count,
            extra_source,(int)out->concept,(int)v->result);
''')
p.write_text(code)

p = root / "r2_ci_prepared_scheduler.h"
code = p.read_text()
marker = '    fprintf(stderr,"G08_REASON_GATE %lld %d %u %d\\n",(long long)v->thread,'
assert code.count(marker) == 1
code = code.replace(marker, r'''
    fprintf(stderr,"G08_GATE_CURSOR %llu %lld %d %zu %zu\n",
        (unsigned long long)g08_clock(CLOCK_MONOTONIC),(long long)v->thread,
        (int)v->result,v->refresh.next,v->refresh.sources.count);
''' + marker)
p.write_text(code)
