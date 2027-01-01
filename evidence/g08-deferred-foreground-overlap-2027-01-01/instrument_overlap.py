"""Observe actual sleep and reasoning transport/commit clocks without pacing changes."""
from pathlib import Path
import sys

root = Path(sys.argv[1])
core = root / "r2.c"
s = core.read_text()
start = "        const unsigned waited_ms = cognitive_pause_ms;"
end = "            (void)nanosleep(&pause, NULL);\n        }"
assert s.count(start) == 1
a=s.index(start)
b=s.index(end,a)
assert b-a<550
head, s=s[:a],s[a:]
s = s.replace(start, '        const unsigned long long overlap_sleep_started=g08_clock(CLOCK_MONOTONIC);\n' + start)
s = s.replace(end, end + r'''
        fprintf(stderr,"G08_WAIT %llu %llu %u\n",overlap_sleep_started,
            (unsigned long long)g08_clock(CLOCK_MONOTONIC),waited_ms);''',1)
core.write_text(head+s)
host = root / "tests/r2_ci_prepared_host_experiment.h"
s = host.read_text()
attempt = "    char *answer=r2_model_generate(R2_CI_REASONING_SYSTEM,in.json,predict);"
commit = "            metric->accepted++;\n            if(r2_cognitive_extended_review_continues"
assert s.count(attempt) == s.count(commit) == 1
s = s.replace(attempt, r'''    fprintf(stderr,"G08_REASON_START %llu\n",(unsigned long long)g08_clock(CLOCK_MONOTONIC));
''' + attempt + r'''
    fprintf(stderr,"G08_REASON_RETURN %llu %d\n",(unsigned long long)g08_clock(CLOCK_MONOTONIC),answer!=NULL);''')
s = s.replace(commit, r'''            fprintf(stderr,"G08_REASON_COMMIT %llu %lld %lld\n",
                (unsigned long long)g08_clock(CLOCK_MONOTONIC),(long long)saved.id,(long long)saved.version);
''' + commit)
host.write_text(s)
