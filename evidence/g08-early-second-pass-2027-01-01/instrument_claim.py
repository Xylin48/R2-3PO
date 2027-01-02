"""Witness exact native claim ownership and interrupt only after a durable fixture claim."""
from pathlib import Path
import sys

path=Path(sys.argv[1])/"r2_ci_prepared_consolidation_lane.h"
s=path.read_text()
s=s.replace('#include "r2_ci_prepared_consolidation.h"', '#include <signal.h>\n#include "r2_ci_prepared_consolidation.h"') if '#include "r2_ci_prepared_consolidation.h"' in s else s
if '#include <signal.h>' not in s:
    i=s.index("#include")
    s=s[:i]+"#include <signal.h>\n"+s[i:]
owner="    int owner=r2_ci_job_owner_tx(q,job->id,job->attempt,&c->claim_owner,0);"
assert s.count(owner)==1
s=s.replace(owner,owner+r'''
    fprintf(stderr,"G08_CLAIM_PROOF %lld %lld %d\n",(long long)job->id,(long long)job->attempt,owner);
''')
entry="    out->claimed=1;"
assert s.count(entry)==1
s=s.replace(entry,entry+r'''
    if(getenv("R2_G08_INTERRUPT_DURABLE_NEW_CLAIM") && id>432) {
        fprintf(stderr,"G08_CLAIM_CUT %lld %lld\n",(long long)id,(long long)job.attempt);
        fflush(stderr);
        raise(SIGSTOP);
    }
''')
path.write_text(s)
