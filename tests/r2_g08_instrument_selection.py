"""Add passive timing to a disposable G08 source archive."""
from pathlib import Path
import sys

header = Path(sys.argv[1])
text = header.read_text()
start = text.index("static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_snapshot_using_tx")
end = text.index("static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_current_using_tx", start)

def replace_once(text, old, new):
    assert text.count(old) == 1, old
    return text.replace(old, new)

clock = """
#include <inttypes.h>
#include <stdio.h>
#include <time.h>

static inline uint64_t r2_g08_selection_clock_ns(void)
{
    struct timespec now={0};
    if(clock_gettime(CLOCK_MONOTONIC,&now)) return 0;
    return (uint64_t)now.tv_sec*UINT64_C(1000000000)+(uint64_t)now.tv_nsec;
}
"""
body = text[start:end]
for anchor, name in (
    ("    if(snapshot) *snapshot=(R2CIPreparedSelectionSnapshot){0};", "begin"),
    ("    R2CIIndexTokens tokens=", "checkpoint"),
    ("    R2CIExtendedAttention attention={0};", "review"),
    ("    const int extended=n;", "attention"),
):
    body = replace_once(body, anchor, f"    const uint64_t {name}_ns=r2_g08_selection_clock_ns();\n" + anchor)
body = replace_once(body, "    return R2_CI_PREPARED_CONCEPT_PROGRESS;\n", '''
    const uint64_t end_ns=r2_g08_selection_clock_ns();
    fprintf(stderr,"[G08 Selection Snapshot] begin=%" PRIu64 " checkpoint=%" PRIu64
        " review=%" PRIu64 " attention=%" PRIu64 " end=%" PRIu64
        " thread=%" PRId64 " version=%" PRId64 " next=%zu\n",
        begin_ns,checkpoint_ns,review_ns,attention_ns,end_ns,s->thread,s->version,s->refresh.next);
    return R2_CI_PREPARED_CONCEPT_PROGRESS;
'''.replace("next=%zu\n",r"next=%zu\n"))
text = text[:start] + clock + body + text[end:]
start = text.index("static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_step")
end = text.index("static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_payload", start)
body = text[start:end]
body = replace_once(body, "    R2CIPreparedConceptStatus rc=r2_ci_prepared_selection_check",
                    "    const uint64_t begin=r2_g08_selection_clock_ns();\n"
                    "    R2CIPreparedConceptStatus rc=r2_ci_prepared_selection_check")
body = replace_once(body, "    rc=r2_ci_prepared_concept_step",
                    "    const uint64_t checked=r2_g08_selection_clock_ns();\n"
                    "    rc=r2_ci_prepared_concept_step")
body = replace_once(body, """    if(rc==R2_CI_PREPARED_CONCEPT_PROGRESS)
        return r2_ci_prepared_selection_check(p,quota,s,0,NULL);
    R2CIConceptReview review={0};
    rc=r2_ci_prepared_selection_check(p,quota,s,1,&review);
    if(rc==R2_CI_PREPARED_CONCEPT_COMPLETE) {s->review=review;s->result=R2_CI_CONCEPT_REFRESH_COMPLETE;}
    return rc;""", r"""    const uint64_t observed=r2_g08_selection_clock_ns();
    const int finish=rc==R2_CI_PREPARED_CONCEPT_COMPLETE;
    R2CIConceptReview review={0};
    rc=r2_ci_prepared_selection_check(p,quota,s,finish,finish?&review:NULL);
    if(finish && rc==R2_CI_PREPARED_CONCEPT_COMPLETE) {s->review=review;s->result=R2_CI_CONCEPT_REFRESH_COMPLETE;}
    const uint64_t end=r2_g08_selection_clock_ns();
    fprintf(stderr,"[G08 Selection Visit] begin=%" PRIu64 " checked=%" PRIu64
        " observed=%" PRIu64 " end=%" PRIu64 " rc=%d thread=%" PRId64 " version=%" PRId64 " next=%zu\n",
        begin,checked,observed,end,(int)rc,s->thread,s->version,s->refresh.next);
    return rc;""")
header.write_text(text[:start] + body + text[end:])
