"""Record nonoverlapping scheduler-unit work with the original policy intact."""
from pathlib import Path
import sys

path = Path(sys.argv[1]) / "tests/r2_ci_prepared_host_experiment.h"
source = path.read_text()
# The historical report predates the additional-maintenance flag.
extra_metric = "-1" if sys.argv[2] == "historical" else "(int)(report.maintenance_extra != 0)"
first = source.index("static unsigned r2_layout_host_tick(uint64_t now)")
last = source.index("static void r2_layout_host_close(void)", first)
body = source[first:last]


def insert(anchor, before="", after="", count=1):
    global body
    if body.count(anchor) != count:
        raise ValueError(f"Unexpected occurrence count for {anchor!r}")
    body = body.replace(anchor, before + anchor + after, 1)


insert("        R2CIPreparedSchedulerReport report={0};", after=r'''
        const uint64_t unit_wall = g08_clock(CLOCK_MONOTONIC);
        const uint64_t unit_cpu = g08_clock(CLOCK_THREAD_CPUTIME_ID);''')
insert("        R2CIPreparedTickStatus status=r2_ci_prepared_scheduler_step_mode(", before=r'''
        const uint64_t dispatch_wall = g08_clock(CLOCK_MONOTONIC);
        const uint64_t dispatch_cpu = g08_clock(CLOCK_THREAD_CPUTIME_ID);
''')
insert("        if(!r2_ci_prepared_aux_connections(&h->placement))", before=r'''
        const uint64_t dispatch_end = g08_clock(CLOCK_MONOTONIC);
        const uint64_t dispatch_cpu_end = g08_clock(CLOCK_THREAD_CPUTIME_ID);
''')
insert("        h->steps++;", before=r'''
        const uint64_t unit_end = g08_clock(CLOCK_MONOTONIC);
        const uint64_t unit_cpu_end = g08_clock(CLOCK_THREAD_CPUTIME_ID);
        fprintf(stderr,"G08_LANE %llu %llu %llu %llu %llu %llu %llu %llu %u %u %d %d\n",
            (unsigned long long)unit_wall,(unsigned long long)dispatch_wall,
            (unsigned long long)dispatch_end,(unsigned long long)unit_end,
            (unsigned long long)unit_cpu,(unsigned long long)dispatch_cpu,
            (unsigned long long)dispatch_cpu_end,(unsigned long long)unit_cpu_end,
            (unsigned)report.lane,r2_prepared_host_metrics_lane(&report),
            (int)status,G08_EXTRA_METRIC);
''')
path.write_text(source[:first] + body.replace("G08_EXTRA_METRIC", extra_metric) + source[last:])
