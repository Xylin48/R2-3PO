"""Add the original-source selection clocks at its own exact scheduler boundaries."""
from pathlib import Path
import re
import sys

root=Path(sys.argv[1])
p=root/"r2_ci_prepared_concept_selection.h"
s=p.read_text()
anchor='#include'
i=s.index(anchor)
s=s[:i]+'#include "g08_owner_clock.h"\n'+s[i:]
pattern=r"(?m)^(static inline [^\n]*\br2_ci_prepared_selection_step\([^{};]*?\)\s*\{)"
s,n=re.subn(pattern,r"\1\n    G08_SCOPE(1);",s)
assert n==1
p.write_text(s)

p=root/"r2_ci_prepared_scheduler.h"
s=p.read_text()
start=s.index("static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_reasoning_input_mode(")
end=s.index("static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_reasoning_input(",start)
b=s[start:end]
anchor="    if(!v->thread || v->result==R2_CI_CONCEPT_REFRESH_PROGRESS)"
assert b.count(anchor)==1
b=b.replace(anchor,r'''
    fprintf(stderr,"G08_GATE_CURSOR %llu %lld %d %zu %zu\n",
        (unsigned long long)g08_clock(CLOCK_MONOTONIC),(long long)v->thread,
        (int)v->result,v->refresh.next,v->refresh.sources.count);
    fprintf(stderr,"G08_REASON_GATE %lld %d %u %d\n",(long long)v->thread,
        (int)v->result,v->preparation_units,model_due);
'''+anchor)
p.write_text(s[:start]+b+s[end:])

p=root/"r2_ci_prepared_recurrent.h"
s=p.read_text()
anchor="        out->concept=r2_ci_prepared_selection_step(p,s->quota,v,read,native,1,yield,yield_ctx);"
assert s.count(anchor)==1
s=s.replace(anchor,r'''
        const size_t before_refresh=v->refresh.next;
        const unsigned long long start_refresh=g08_clock(CLOCK_MONOTONIC);
'''+anchor+r'''
        fprintf(stderr,"G08_REFRESH %llu %lld %lld %zu %zu %zu %d %d %d\n",
            start_refresh,(long long)v->thread,(long long)v->version,
            before_refresh,v->refresh.next,v->refresh.sources.count,
            extra_source,(int)out->concept,(int)v->result);
''')
p.write_text(s)
