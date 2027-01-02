"""Trace the original serialized option selector and actual formation admissions."""
from pathlib import Path
import sys

p = Path(sys.argv[1])/"tests/r2_ci_prepared_host_experiment.h"
s = p.read_text()
marks = {
    "    char *answer=r2_model_generate(R2_CI_FORMATION_SYSTEM,data,predict);": r'''
    const R2CIConceptSelection *selected=&h->scheduler.core.recurrent.selection;
    fprintf(stderr,"G08_ARB_FORM %llu %lld %lld %d %zu %zu %d %lld\n",
        (unsigned long long)g08_clock(CLOCK_MONOTONIC),(long long)selected->thread,
        (long long)selected->version,(int)selected->result,selected->refresh.next,
        selected->refresh.sources.count,h->formation_first,(long long)in.offer.id);
''',
    "            if(rc==R2_CI_PREPARED_FORM_ACKED) {": r'''
            fprintf(stderr,"G08_ARB_FORM_RESULT %llu %lld %d\n",
                (unsigned long long)g08_clock(CLOCK_MONOTONIC),(long long)in.offer.id,(int)rc);
''',
    "        int first=h->formation_first;": r'''
        const R2CIConceptSelection *selected=&h->scheduler.core.recurrent.selection;
        fprintf(stderr,"G08_ARB_BEGIN %llu %d %d %lld %lld %d %zu %zu\n",
            (unsigned long long)g08_clock(CLOCK_MONOTONIC),h->formation_first,r2_prepared_host_model_due(h,now),
            (long long)selected->thread,(long long)selected->version,(int)selected->result,
            selected->refresh.next,selected->refresh.sources.count);
''',
    "        if(!used && !h->recovery_pause) {": r'''
        fprintf(stderr,"G08_ARB_FIRST %llu %d %d\n",
            (unsigned long long)g08_clock(CLOCK_MONOTONIC),first,used);
''',
    "        if(used) {h->maintenance_due=1;h->optional++;h->formation_first=!first;}": r'''
        fprintf(stderr,"G08_ARB_USED %llu %d %d\n",
            (unsigned long long)g08_clock(CLOCK_MONOTONIC),first,used);
''',

}
for anchor,line in marks.items():
    assert s.count(anchor)==1,anchor
    s=s.replace(anchor,line+anchor)
a=s.index("static int r2_prepared_host_reasoning_tick_impl(")
b=s.index("static int r2_prepared_host_formation_tick(",a)
anchor="    if(n!=R2_CI_PREPARED_TICK_INPUT) {"
body=s[a:b]
assert body.count(anchor)==1
probe='    fprintf(stderr,"G08_ARB_REASON_RESULT %llu %d\\n",(unsigned long long)g08_clock(CLOCK_MONOTONIC),(int)n);\n'
p.write_text(s[:a]+body.replace(anchor,probe+anchor)+s[b:])
