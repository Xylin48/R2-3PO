"""Observe the original reason-input gate without changing its outcomes."""
import sys
from pathlib import Path

p = Path(sys.argv[1])/"r2_ci_prepared_scheduler.h"
s = p.read_text()
a=s.index("static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_reasoning_input_mode(")
b=s.index("static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_reasoning_input(",a)
body=s[a:b]
patches={
    "    if(!v->thread || v->result==R2_CI_CONCEPT_REFRESH_PROGRESS)": r'''
    fprintf(stderr,"G08_REASON_GATE %lld %d %u %d\n",(long long)v->thread,
        (int)v->result,v->preparation_units,model_due);
    if(!v->thread || v->result==R2_CI_CONCEPT_REFRESH_PROGRESS)''',
    "    if(recovery!=R2_CI_PREPARED_TICK_IDLE) return recovery;":r'''
    fprintf(stderr,"G08_REASON_PROJECTION %d\n",(int)recovery);
    if(recovery!=R2_CI_PREPARED_TICK_IDLE) return recovery;''',
    "        if(host_result==R2_CI_PREPARED_EXT_BUILD_AUDIT":r'''
        fprintf(stderr,"G08_REASON_BUILD %d\n",(int)host_result);
        if(host_result==R2_CI_PREPARED_EXT_BUILD_AUDIT''',
}
for old,new in patches.items():
    assert body.count(old)==1
    body=body.replace(old,new)
p.write_text(s[:a]+body+s[b:])
