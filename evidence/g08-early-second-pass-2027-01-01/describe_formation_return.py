"""Attach actual native dispatcher and formation visit values to the return witness."""
from pathlib import Path
import sys

p=Path(sys.argv[1])/"tests/r2_ci_prepared_host_experiment.h"
s=p.read_text()
for label in ("context-deferred","prepared-no-input"):
    old=f'fprintf(stderr,"G08_FORM_PATH %llu {label}\\n",(unsigned long long)g08_clock(CLOCK_MONOTONIC));'
    new=f'fprintf(stderr,"G08_FORM_PATH %llu {label} %d %d\\n",(unsigned long long)g08_clock(CLOCK_MONOTONIC),(int)n,(int)report.visit);'
    assert s.count(old)==1,label
    s=s.replace(old,new)
p.write_text(s)
