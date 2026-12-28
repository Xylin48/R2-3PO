"""Instrument the source reservation writer in a disposable test checkout."""
from pathlib import Path
import sys

path = Path(sys.argv[1]) / "r2_ci_prepared_source.h"
source = path.read_text()
a = source.index("static inline R2CIPreparedSourceResult r2_ci_prepared_write_source_proof")
b = source.index("static inline R2CIPreparedSourceResult r2_ci_prepared_write_source(", a)
body = source[a:b]


def patch(old, new):
    global body
    assert body.count(old) == 1, old
    body = body.replace(old, new)


clock = """
#include <stdio.h>
#include <inttypes.h>
#include <time.h>
static inline uint64_t r2_g08_writer_clock(void)
{
    struct timespec now={0};
    if(clock_gettime(CLOCK_MONOTONIC,&now)) return 0;
    return (uint64_t)now.tv_sec*UINT64_C(1000000000)+(uint64_t)now.tv_nsec;
}
"""
patch("    sqlite3_int64 source_start=", """
    struct {
        uint64_t start,reserved,authenticated,staged,previewed,validated,
                 next_cut,commit,release;
        int reusable,bounded,local_only,trace_uncertain;
    } timing={.start=r2_g08_writer_clock()};
    sqlite3_int64 source_start=""")
for anchor, field in (
    ("    if(r2_ci_prepared_current_proof_tx(source,target,m,proof,&cut)) goto done;", "reserved"),
    ("    if(sqlite3_set_authorizer(target,r2_ci_prepared_read_authorize,&target_guard)!=SQLITE_OK) goto done;", "authenticated"),
    ("    int local_only=reusable && stage.canonical_untouched && !rc;", "staged"),
    ("    /* Both starting roles were authenticated.", "previewed"),
    ("    if(reusable && !r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&next)", "validated"),
    ('    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) {', "next_cut"),
):
    patch(anchor, f"    timing.{field}=r2_g08_writer_clock();\n" + anchor)
patch("    if(preview || (!local_only &&", """    timing.bounded=bounded;timing.reusable=reusable;timing.local_only=local_only;
    timing.trace_uncertain=preview_trace.uncertain;
    if(preview || (!local_only &&""")
patch("        committed=1;status=", "        timing.commit=r2_g08_writer_clock();\n        committed=1;status=")
patch("    if(committed) *out=group;", r"""    if(committed) {
        timing.release=r2_g08_writer_clock();
        fprintf(stderr,"[G08 Writer Stage] begin=%" PRIu64 " reserved=%" PRIu64 " authenticated=%" PRIu64
            " staged=%" PRIu64 " previewed=%" PRIu64 " validated=%" PRIu64
            " next_cut=%" PRIu64 " commit=%" PRIu64 " end=%" PRIu64
            " reusable=%d bounded=%d local_only=%d trace_uncertain=%d"
            " first=%" PRId64 " last=%" PRId64 "\n",
            timing.start,timing.reserved,timing.authenticated,timing.staged,timing.previewed,
            timing.validated,timing.next_cut,timing.commit,timing.release,
            timing.reusable,timing.bounded,timing.local_only,timing.trace_uncertain,group.first,group.last);
        *out=group;
    }""")
path.write_text(source[:a]+clock+body+source[b:])
