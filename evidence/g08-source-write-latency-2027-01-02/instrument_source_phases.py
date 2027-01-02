"""Timing-only overlay of original source writer phases, with scheduler-owned roots.
Preserve original SQLite calls, callbacks, control flow, return values and transactions.
Run after original owner, scheduler and refresh instrumentation.
"""
import sys
from pathlib import Path

root=Path(sys.argv[1])
def once(s,a,b):
    assert s.count(a)==1,(a,s.count(a))
    return s.replace(a,b,1)

clock=root/"g08_owner_clock.h"
s=clock.read_text()
s=once(s,"static _Thread_local unsigned g08_depth, g08_count;",
       "static _Thread_local unsigned g08_depth, g08_count;\nstatic _Thread_local int g08_dispatch_active;")
clock.write_text(s)

host=root/"tests/r2_ci_prepared_host_experiment.h"
s=host.read_text()
s=once(s,"        R2CIPreparedTickStatus status=r2_ci_prepared_scheduler_step_mode(",
       "        g08_dispatch_active=1;\n        R2CIPreparedTickStatus status=r2_ci_prepared_scheduler_step_mode(")
s=once(s,"        const uint64_t dispatch_end = g08_clock(CLOCK_MONOTONIC);",
       "        g08_dispatch_active=0;\n        const uint64_t dispatch_end = g08_clock(CLOCK_MONOTONIC);")
host.write_text(s)

# Root only in the actual native scheduler dispatch, not arbitrary
# other threads. Inside selected-source steps these remain nested.
p=root/"r2_ci_prepared_source.h"
s=p.read_text()
s=once(s,"    G08_SCOPE(0);","    G08_SCOPE(g08_dispatch_active);")
macro=r'''
#define G08_WRITE_PHASE(label, expression) __extension__ ({ \
    G08Scope phase __attribute__((cleanup(g08_stop))); \
    g08_start(&phase, (label), 0); \
    (expression); \
})
'''
s=once(s,'#include "r2_ci_prepared_delivery.h"','#include "r2_ci_prepared_delivery.h"\n'+macro)
anchors=[["source_begin","sqlite3_exec(source,\"BEGIN IMMEDIATE;\",NULL,NULL,NULL)"],["target_preview_begin","sqlite3_exec(target,\"BEGIN IMMEDIATE;\",NULL,NULL,NULL)"],["source_cut_auth","r2_ci_prepared_current_proof_tx(source,target,m,proof,&cut)"],["source_prior_images","r2_ci_prepared_prior_images_tx(source,target,m,&cut,proof->checked_span_width)"],["source_stage","r2_ci_prepared_stage_group_observed_tx(source,m,write,context,&group,\n        reusable?&cut:NULL,start.checked_span_width,reusable?&stage:NULL)"],["source_callback","write(&w,context)"],["source_preview","r2_ci_prepared_group_images_span_tx(source,target,m,&group,1,&direct,stage.checked_span_width)"],["source_roles_snapshot","r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&next)"],["source_commit","sqlite3_exec(source,\"COMMIT;\",NULL,NULL,NULL)"],["source_target_release","r2_ci_prepared_rollback_owned(target)"],["source_release","r2_ci_prepared_rollback_owned(source)"],["source_proof_release","r2_ci_prepared_cut_release_versions(&next)"]]
for label,old in anchors:
    s=once(s,old,f'G08_WRITE_PHASE("{label}", {old})')
s=once(s,"\n#endif","\n#undef G08_WRITE_PHASE\n#endif")
p.write_text(s)

# Measure independent downstream owner transactions in other lanes too.
p=root/"r2_ci_prepared_delivery.h"
s=p.read_text()
assert s.count("    G08_SCOPE(0);")==2
s=s.replace("    G08_SCOPE(0);","    G08_SCOPE(g08_dispatch_active);")
for label,db in (("publication_commit","target"),("ack_commit","source")):
    old=f'sqlite3_exec({db},"COMMIT;",NULL,NULL,NULL)'
    s=once(s,old,f'g08_sql({db},"COMMIT;","{label}")')
p.write_text(s)
