"""Add timestamps to the existing guarded observation stages in a scratch copy."""
from pathlib import Path
import sys


def replace_once(text, old, new):
    assert text.count(old) == 1, old
    return text.replace(old, new)


root = Path(sys.argv[1])
name = root / "r2_ci_prepared_evidence.h"
text = name.read_text()
start = text.index("static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe_proof_using")
end = text.index("static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe_using", start)
body = text[start:end]
clock = """
#include <inttypes.h>
#include <stdio.h>
#include <time.h>
static inline uint64_t r2_g08_native_stage_clock(void)
{
    struct timespec now={0};
    if(clock_gettime(CLOCK_MONOTONIC,&now)) return 0;
    return (uint64_t)now.tv_sec*UINT64_C(1000000000)+(uint64_t)now.tv_nsec;
}
"""
for anchor, stage in (
    ("    R2CIPreparedOpenState state=", "begin"),
    ("    R2CIPreparedEvidencePlan plan=", "opened"),
    ("    /* Delivery of an accepted decision", "registry"),
    ("    R2CIPreparedGroup group=", "read"),
    ("    status=R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED;\n    R2CIPreparedDeliveryResult publication=", "written"),
):
    body = replace_once(body, anchor, f"    const uint64_t {stage}_at=r2_g08_native_stage_clock();\n" + anchor)
old = """    if((publication!=R2_CI_PREPARED_DELIVERY_APPLIED && publication!=R2_CI_PREPARED_DELIVERY_REPLAY) ||
        !r2_ci_prepared_group_equal(&group,&projected) ||
        r2_ci_prepared_ack_next_proof(source,target,m,proof,&acked)!=R2_CI_PREPARED_DELIVERY_ACKED ||
        !r2_ci_prepared_group_equal(&group,&acked) || r2_ci_prepared_evidence_confirm_proof(source,target,m,proof,&group,&plan.result)) goto done;"""
new = r"""    if((publication!=R2_CI_PREPARED_DELIVERY_APPLIED && publication!=R2_CI_PREPARED_DELIVERY_REPLAY) ||
        !r2_ci_prepared_group_equal(&group,&projected)) goto done;
    const uint64_t projected_at=r2_g08_native_stage_clock();
    if(r2_ci_prepared_ack_next_proof(source,target,m,proof,&acked)!=R2_CI_PREPARED_DELIVERY_ACKED ||
        !r2_ci_prepared_group_equal(&group,&acked)) goto done;
    const uint64_t acked_at=r2_g08_native_stage_clock();
    if(r2_ci_prepared_evidence_confirm_proof(source,target,m,proof,&group,&plan.result)) goto done;
    const uint64_t confirmed_at=r2_g08_native_stage_clock();
    fprintf(stderr,"[G08 Evidence Stage] begin=%" PRIu64 " opened=%" PRIu64 " registry=%" PRIu64
        " read=%" PRIu64 " written=%" PRIu64 " projected=%" PRIu64 " acked=%" PRIu64
        " confirmed=%" PRIu64 " owner=%d native_id=%" PRId64 "\n",
        begin_at,opened_at,registry_at,read_at,written_at,projected_at,acked_at,confirmed_at,(int)key->owner,key->id);"""
body = replace_once(body, old, new)
name.write_text(text[:start] + clock + body + text[end:])

name = root / "r2_ci_prepared_concept_refresh.h"
text = name.read_text()
start = text.index("static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_step")
end = text.index("/* Native reread and exact revision comparison", start)
body = text[start:end]
body = replace_once(body, "        s=r2_ci_prepared_concept_feedback(p,&v.revision);", r"""        const uint64_t began=r2_g08_native_stage_clock();
        s=r2_ci_prepared_concept_feedback(p,&v.revision);
        fprintf(stderr,"[G08 Evidence Feedback] begin=%" PRIu64
            " end=%" PRIu64 " native_id=%" PRId64 " result=%d\n",
            began,r2_g08_native_stage_clock(),key->id,(int)s);""")
name.write_text(text[:start]+body+text[end:])
