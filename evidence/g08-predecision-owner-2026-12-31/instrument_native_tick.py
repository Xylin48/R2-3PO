"""Log actual optional preparation credit and original pause decisions."""
import sys
from pathlib import Path

p = Path(sys.argv[1])/"tests/r2_ci_prepared_host_experiment.h"
s = p.read_text()
a = "        if(n==R2_CI_PREPARED_TICK_PROGRESS) metric->preparation_progress++;"
b = "    h->fast_slices+=pause<R2_CI_IDLE_PAUSE_MS;"
reason_start = s.index("static int r2_prepared_host_reasoning_tick_impl(")
reason_end = s.index("static int r2_prepared_host_formation_tick(", reason_start)
scope = s[reason_start:reason_end]
assert scope.count(a) == s.count(b) == 1
scope = scope.replace(a,a+r'''
        fprintf(stderr,"G08_OPTIONAL %llu %d %llu\n",
            (unsigned long long)now,(int)n,(unsigned long long)metric->preparation_progress);
''')
s = s[:reason_start] + scope + s[reason_end:]
s = s.replace(b,b+r'''
    fprintf(stderr,"G08_SLICE %llu %llu %u %llu %llu\n",
        (unsigned long long)started,(unsigned long long)(ended-started),pause,
        (unsigned long long)before_preparation,
        (unsigned long long)reasoning->preparation_progress);
''')
p.write_text(s)
