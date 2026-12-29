"""Passive predecision timing on scratch host copies only."""
from pathlib import Path
import sys

root=Path(sys.argv[1])
def one(text,old,new):
    assert text.count(old)==1,(old,text.count(old))
    return text.replace(old,new)
def part(text,start,end,fn):
    a=text.index(start)
    b=text.index(end,a)
    return text[:a]+fn(text[a:b])+text[b:]

p=root/"r2.c"
s=p.read_text()
# Use the original host clock, not a substituted scheduler clock.
def legacy(t):
    t=one(t,"    R2CIConceptContinuation v = {0};","    uint64_t g08_begin=r2_log_elapsed_ms();\n    R2CIConceptContinuation v = {0};")
    t=one(t,"    const R2CIExtendedProgress *extended", "    uint64_t g08_preflight=r2_log_elapsed_ms();\n    const R2CIExtendedProgress *extended")
    t=one(t,"        if (!advanced && audit == R2_CI_EXT_AUDIT_COMPLETE)\n            advanced = r2_ci_extended_stage_step(&r->maintenance, runtime->work, runtime->queue,\n                runtime->index, s->thread, s->version) == 1;",
          """        uint64_t g08_audit=r2_log_elapsed_ms();
        int g08_stage=0;
        if (!advanced && audit == R2_CI_EXT_AUDIT_COMPLETE) {
            g08_stage=1;
            advanced = r2_ci_extended_stage_step(&r->maintenance, runtime->work, runtime->queue,
                runtime->index, s->thread, s->version) == 1;
        }
        fprintf(stderr,"[G08 Predecision] thread=%" PRId64 " version=%" PRId64 " begin=%" PRIu64 " preflight=%" PRIu64 " offer=%" PRIu64 " audit=%" PRIu64 " end=%" PRIu64 " status=%d stage=%d advanced=%d units=%u\\n",
            s->thread,s->version,g08_begin,g08_preflight,g08_preflight,g08_audit,r2_log_elapsed_ms(),audit,g08_stage,advanced,s->preparation_units);""")
    return t
s=part(s,"static int r2_cognitive_reasoning_tick_impl(","static int r2_cognitive_formation_tick_impl(",legacy)
# Legacy host timing records real pause and the selected continuation at each dispatch.
def tick(t):
    t=one(t,"                R2CISchedulerStatus result = r2_ci_scheduler_step_select(&cognitive,",
          "                uint64_t g08_dispatch=r2_log_elapsed_ms();\n                R2CISchedulerStatus result = r2_ci_scheduler_step_select(&cognitive,")
    t=one(t,"                /* Staging commits frames before the native freshness",
          """                fprintf(stderr,"[G08 Dispatch] begin=%" PRIu64 " end=%" PRIu64 " lane=%d result=%d thread=%" PRId64 " version=%" PRId64 " selection=%d\\n",
                    g08_dispatch,r2_log_elapsed_ms(),(int)report.step.lane,(int)result,cognitive.recurrent.selection.thread,cognitive.recurrent.selection.version,(int)cognitive.recurrent.selection.result);
                /* Staging commits frames before the native freshness""")
    t=one(t,"            if (cognitive_trace) {\n                cognitive_metrics.slices++;",
          """            fprintf(stderr,"[G08 Tick] begin=%" PRIu64 " end=%" PRIu64 " pause=%u thread=%" PRId64 " version=%" PRId64 " selection=%d preparation=%" PRIu64 "\\n",
                cognitive_started,cognitive_finished,cognitive_pause_ms,cognitive.recurrent.selection.thread,cognitive.recurrent.selection.version,(int)cognitive.recurrent.selection.result,reasoning->preparation_progress-before_preparation);
            if (cognitive_trace) {
                cognitive_metrics.slices++;""")
    return t
s=part(s,"        if (cognitive.ready) {\n            if (r2_cognitive_scheduler_yield(NULL)) {","#endif /* original three-role host */",tick)
p.write_text(s)

p=root/"tests/r2_ci_single_host_experiment.h"
s=p.read_text()
def single(t):
    t=one(t,"    R2CIConceptContinuation continuation={0};","    uint64_t g08_begin=r2_log_elapsed_ms();\n    R2CIConceptContinuation continuation={0};")
    t=one(t,"    const R2CIExtendedProgress *ext=", "    uint64_t g08_preflight=r2_log_elapsed_ms();\n    const R2CIExtendedProgress *ext=")
    t=one(t,"        if(!offered) {","        uint64_t g08_offer=r2_log_elapsed_ms();\n        if(!offered) {")
    t=one(t,"            if(!advanced && audit==R2_CI_EXT_AUDIT_COMPLETE)\n                advanced=r2_ci_single_file_stage_build(h->db,&h->expected,v->selection.thread,\n                    v->selection.version,manifest)==1;",
          """            uint64_t g08_audit=r2_log_elapsed_ms();
            int g08_stage=0;
            if(!advanced && audit==R2_CI_EXT_AUDIT_COMPLETE) {
                g08_stage=1;
                advanced=r2_ci_single_file_stage_build(h->db,&h->expected,v->selection.thread,
                    v->selection.version,manifest)==1;
            }
            fprintf(stderr,"[G08 Predecision] thread=%" PRId64 " version=%" PRId64 " begin=%" PRIu64 " preflight=%" PRIu64 " offer=%" PRIu64 " audit=%" PRIu64 " end=%" PRIu64 " status=%d stage=%d advanced=%d units=%u\\n",
                v->selection.thread,v->selection.version,g08_begin,g08_preflight,g08_offer,g08_audit,r2_log_elapsed_ms(),audit,g08_stage,advanced,v->selection.preparation_units);""")
    return t
s=part(s,"static int r2_single_host_reasoning_tick_impl(","static int r2_single_host_formation_tick(",single)
def single_tick(t):
    t=one(t,"        int rc=r2_ci_single_file_scheduler_step_select(s,&h->selected,h->reasoning,",
          "        uint64_t g08_dispatch=r2_log_elapsed_ms();\n        int rc=r2_ci_single_file_scheduler_step_select(s,&h->selected,h->reasoning,")
    t=one(t,"        if(report.lane==R2_CI_SINGLE_LANE_EXTENDED",
          """        fprintf(stderr,"[G08 Dispatch] begin=%" PRIu64 " end=%" PRIu64 " lane=%d result=%d thread=%" PRId64 " version=%" PRId64 " selection=%d\\n",
            g08_dispatch,r2_log_elapsed_ms(),(int)report.lane,rc,h->selected.selection.thread,h->selected.selection.version,(int)h->selected.selection.result);
        if(report.lane==R2_CI_SINGLE_LANE_EXTENDED""")
    t=one(t,"    h->fast_slices+=pause<R2_CI_IDLE_PAUSE_MS;",
          """    fprintf(stderr,"[G08 Tick] begin=%" PRIu64 " end=%" PRIu64 " pause=%u thread=%" PRId64 " version=%" PRId64 " selection=%d preparation=%" PRIu64 "\\n",
        started,ended,pause,h->selected.selection.thread,h->selected.selection.version,(int)h->selected.selection.result,reasoning->preparation_progress-before_preparation);
    h->fast_slices+=pause<R2_CI_IDLE_PAUSE_MS;""")
    return t
s=part(s,"static unsigned r2_layout_host_tick(","static void r2_layout_host_close(",single_tick)
p.write_text(s)
