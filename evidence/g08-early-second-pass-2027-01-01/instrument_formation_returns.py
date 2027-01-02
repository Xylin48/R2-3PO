"""Tag exact original formation exits without changing lane admission or waits."""
from pathlib import Path
import sys

p=Path(sys.argv[1])/"tests/r2_ci_prepared_host_experiment.h"
s=p.read_text()
a=s.index("static int r2_prepared_host_formation_tick_impl(")
b=s.index("static int r2_prepared_host_reasoning_tick_impl(",a)
body=s[a:b]
def log(label):
    return 'fprintf(stderr,"G08_FORM_PATH %llu '+label+'\\n",(unsigned long long)g08_clock(CLOCK_MONOTONIC));'
substitutions={
    "        metric->context_deferrals++;return 1;":"context-deferred",
    "        return n==R2_CI_PREPARED_TICK_PROGRESS || n==R2_CI_PREPARED_TICK_YIELDED;":"prepared-no-input",
    "    if(!data) return 1;":"input-serialization",
    "        free(data);return 1;":"input-budget-or-yield",
    "    free(answer);return 1;":"model-return",
}
for needle,label in substitutions.items():
    assert body.count(needle)==(2 if label=="input-budget-or-yield" else 1)
    if label=="input-budget-or-yield":
        body=body.replace(needle,"        "+log("input-budget")+"\n"+needle,1)
        k=body.rindex(needle)
        body=body[:k]+"        "+log("pre-transport-yield")+"\n"+body[k:]
    elif label=="input-serialization":
        body=body.replace(needle,"    if(!data) {"+log(label)+"return 1;}")
    else:
        body=body.replace(needle,"        "+log(label)+"\n"+needle)
p.write_text(s[:a]+body+s[b:])
