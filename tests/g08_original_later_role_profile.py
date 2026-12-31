"""Measurement-only overlay for exact original G08 deferred control.

No SQL, role/transaction checks, pacing, or source decisions are replaced.
Original source remains in Git. The overlay is applied only to disposable
exported source. Timing includes probe overhead, never acceptance credit.
"""
import argparse
import hashlib
from pathlib import Path

PINS = {
    "r2_ci_prepared_role.h": "572801b42acb9395d0fe5dffcb1b52c5e17b0c2f",
    "r2_ci_prepared_delivery.h": "b7d85e960bcaad299614cfbc5f679701029aaba4",
    "r2_ci_prepared_apply.h": "b94b813354cd8d98f2c20f787c3c99387a9e3b2c",
}
DRIVER = "f231a6ead93e1f98e009995ed3f89cd58651ff68"

def gitblob(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()

def read_pinned(path, expected):
    data = path.read_bytes()
    assert gitblob(data) == expected, (path, gitblob(data), expected)
    return data.decode("utf-8")

def once(text, before, after):
    assert text.count(before) == 1, (before, text.count(before))
    return text.replace(before, after, 1)

SUPPORT = r'''
/* G08 diagnostic only. Observe existing boundaries; no new SQL. */
#include <time.h>
#include <stdatomic.h>
typedef struct {
    const char *kind,*phase,*file;
    int line,role,rc,st0,st1,cat_n;
    const void *db;
    sqlite3_int64 ch0,ch1,src_ch,dst_ch,cursor;
    int src_state,dst_state;
    uint64_t w0,w1,c0,c1,cat_w,cat_c;
} R2G08RoleEvent;
typedef struct {
    uint64_t id,w0,c0,cat_w,cat_c;
    int active,kind,role_active,cat_n,n,dropped,nested,bad_clock;
    const char *phase;
    sqlite3 *source,*target;
    const void *manifest;
    R2G08RoleEvent events[256];
} R2G08RoleTrace;
static _Thread_local R2G08RoleTrace r2_g08_trace;
static _Atomic uint64_t r2_g08_sequence=0;
static inline uint64_t r2_g08_clock(clockid_t id)
{
    struct timespec t;
    if(clock_gettime(id,&t)) {r2_g08_trace.bad_clock=1;return 0;}
    return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
}
static inline int r2_g08_state(sqlite3 *db)
{return db?sqlite3_txn_state(db,"main"):-1;}
static inline sqlite3_int64 r2_g08_changes(sqlite3 *db)
{return db?sqlite3_total_changes64(db):-1;}
static inline void r2_g08_record(R2G08RoleEvent e)
{
    R2G08RoleTrace *t=&r2_g08_trace;
    if(t->n<(int)(sizeof(t->events)/sizeof(t->events[0]))) t->events[t->n++]=e;
    else t->dropped++;
}
static inline void r2_g08_mark(const char *phase)
{
    R2G08RoleTrace *t=&r2_g08_trace;
    if(!t->active) return;
    t->phase=phase;
    R2G08RoleEvent e={.kind="mark",.phase=phase,.file="-",.line=0,.role=-1,.cursor=-1,
        .src_ch=r2_g08_changes(t->source),.dst_ch=r2_g08_changes(t->target),
        .src_state=r2_g08_state(t->source),.dst_state=r2_g08_state(t->target),
        .w0=r2_g08_clock(CLOCK_MONOTONIC),.c0=r2_g08_clock(CLOCK_THREAD_CPUTIME_ID)};
    e.w1=e.w0;e.c1=e.c0;r2_g08_record(e);
}
static inline int r2_g08_begin(int kind,sqlite3 *source,sqlite3 *target,const void *manifest)
{
    R2G08RoleTrace *t=&r2_g08_trace;
    if(t->active) {t->nested++;return 0;}
    t->active=1;t->kind=kind;t->source=source;t->target=target;t->manifest=manifest;
    t->id=atomic_fetch_add_explicit(&r2_g08_sequence,1,memory_order_relaxed)+1;
    t->n=0;t->dropped=0;t->nested=0;t->bad_clock=0;t->role_active=0;t->phase="entry";
    t->w0=r2_g08_clock(CLOCK_MONOTONIC);t->c0=r2_g08_clock(CLOCK_THREAD_CPUTIME_ID);
    r2_g08_mark("entry");
    return 1;
}
static inline void r2_g08_end(int rc,int64_t first,int64_t last)
{
    R2G08RoleTrace *t=&r2_g08_trace;
    r2_g08_mark("returned");
    uint64_t c1=r2_g08_clock(CLOCK_THREAD_CPUTIME_ID),w1=r2_g08_clock(CLOCK_MONOTONIC);
    t->active=0;
    /* Emit after original delivery function returned, outside its
       reservations on ordinary paths. A cleanup failure stays visible. */
    flockfile(stderr);
    fprintf(stderr,"G08SCOPE\t%llu\t%d\t%d\t%lld\t%lld\t%p\t%p\t%p\t%llu\t%llu\t%llu\t%llu\t%d\t%d\t%d\t%d\n",
        (unsigned long long)t->id,t->kind,rc,(long long)first,(long long)last,
        (void *)t->source,(void *)t->target,(void *)t->manifest,
        (unsigned long long)t->w0,(unsigned long long)w1,(unsigned long long)t->c0,
        (unsigned long long)c1,t->n,t->dropped,t->nested,t->bad_clock);
    for(int i=0;i<t->n;i++) {
        const R2G08RoleEvent *e=&t->events[i];
        fprintf(stderr,"G08EV\t%llu\t%d\t%s\t%s\t%s\t%d\t%d\t%d\t%p\t%d\t%d\t%lld\t%lld\t%lld\t%lld\t%lld\t%d\t%d\t%llu\t%llu\t%llu\t%llu\t%d\t%llu\t%llu\n",
            (unsigned long long)t->id,i,e->kind,e->phase,e->file,e->line,e->role,e->rc,
            (void *)e->db,e->st0,e->st1,(long long)e->ch0,(long long)e->ch1,
            (long long)e->src_ch,(long long)e->dst_ch,(long long)e->cursor,
            e->src_state,e->dst_state,(unsigned long long)e->w0,(unsigned long long)e->w1,
            (unsigned long long)e->c0,(unsigned long long)e->c1,e->cat_n,
            (unsigned long long)e->cat_w,(unsigned long long)e->cat_c);
    }
    funlockfile(stderr);
}
'''
CAT = r'''
static inline int r2_g08_catalog(sqlite3 *db,unsigned char out[32],int role)
{
    R2G08RoleTrace *t=&r2_g08_trace;
    if(!t->active || !t->role_active) return r2_ci_prepared_catalog_hash_role(db,out,role);
    uint64_t w=r2_g08_clock(CLOCK_MONOTONIC),c=r2_g08_clock(CLOCK_THREAD_CPUTIME_ID);
    int rc=r2_ci_prepared_catalog_hash_role(db,out,role);
    uint64_t c1=r2_g08_clock(CLOCK_THREAD_CPUTIME_ID),w1=r2_g08_clock(CLOCK_MONOTONIC);
    t->cat_n++;t->cat_w+=w1>=w?w1-w:0;t->cat_c+=c1>=c?c1-c:0;
    return rc;
}
#define r2_ci_prepared_catalog_hash_role(db,out,role) r2_g08_catalog((db),(out),(role))
'''
ROLE = r'''
static inline int r2_g08_role(sqlite3 *db,const R2CIPreparedManifest *m,int role,R2CIPreparedCursor *out,
    const char *file,int line)
{
    R2G08RoleTrace *t=&r2_g08_trace;
    if(!t->active) return r2_ci_prepared_role_identity_tx(db,m,role,out);
    R2G08RoleEvent e={.kind="role",.phase=t->phase,.file=file,.line=line,.role=role,.db=db,
        .st0=r2_g08_state(db),.ch0=r2_g08_changes(db),.cursor=-1,
        .src_state=r2_g08_state(t->source),.dst_state=r2_g08_state(t->target),
        .src_ch=r2_g08_changes(t->source),.dst_ch=r2_g08_changes(t->target)};
    t->role_active=1;t->cat_n=0;t->cat_w=0;t->cat_c=0;
    e.w0=r2_g08_clock(CLOCK_MONOTONIC);e.c0=r2_g08_clock(CLOCK_THREAD_CPUTIME_ID);
    int rc=r2_ci_prepared_role_identity_tx(db,m,role,out);
    e.c1=r2_g08_clock(CLOCK_THREAD_CPUTIME_ID);e.w1=r2_g08_clock(CLOCK_MONOTONIC);
    t->role_active=0;e.cat_n=t->cat_n;e.cat_w=t->cat_w;e.cat_c=t->cat_c;
    e.rc=rc;e.st1=r2_g08_state(db);e.ch1=r2_g08_changes(db);
    if(!rc && out) e.cursor=out->after;
    r2_g08_record(e);return rc;
}
#define r2_ci_prepared_role_identity_tx(db,m,role,out) r2_g08_role((db),(m),(role),(out),__FILE__,__LINE__)
'''

def instrument(root):
    p = root / "r2_ci_prepared_role.h"
    s = read_pinned(p,PINS[p.name])
    s = once(s,"#include <openssl/evp.h>\n","#include <openssl/evp.h>\n"+SUPPORT)
    s = once(s,"static inline int r2_ci_prepared_catalog_hash(sqlite3",CAT+"\nstatic inline int r2_ci_prepared_catalog_hash(sqlite3")
    assert s.endswith("#endif\n")
    p.write_text(s[:-7]+ROLE+"\n#endif\n")
    p = root / "r2_ci_prepared_apply.h"
    s = read_pinned(p,PINS[p.name])
    s = once(s,'    if(apply && sqlite3_create_function_v2(target,"r2_ci_apply_projection_v1",0,SQLITE_UTF8,NULL,r2_ci_prepared_mirror_gate,NULL,NULL,NULL)!=SQLITE_OK) return -1;',
        '    if(apply) r2_g08_mark("typed_gate_install_before");\n    if(apply && sqlite3_create_function_v2(target,"r2_ci_apply_projection_v1",0,SQLITE_UTF8,NULL,r2_ci_prepared_mirror_gate,NULL,NULL,NULL)!=SQLITE_OK) return -1;')
    s = once(s,"    if(ok) while((rc=sqlite3_step(events))==SQLITE_ROW) {",
        '    if(apply) r2_g08_mark("typed_mutations_may_begin");\n    if(ok) while((rc=sqlite3_step(events))==SQLITE_ROW) {')
    s = once(s,"    int a=sqlite3_finalize(events),b=sqlite3_finalize(spans);",
        '    if(apply) r2_g08_mark("typed_mutations_finished");\n    int a=sqlite3_finalize(events),b=sqlite3_finalize(spans);')
    p.write_text(s)
    p = root / "r2_ci_prepared_delivery.h"
    s = read_pinned(p,PINS[p.name])
    for name,kind in (("project",1),("ack",2)):
        impl=f"r2_ci_prepared_{name}_next_proof"
        public=f"static inline R2CIPreparedDeliveryResult r2_ci_prepared_{name}_next(sqlite3"
        s=once(s,f"static inline R2CIPreparedDeliveryResult {impl}(sqlite3",f"static inline R2CIPreparedDeliveryResult {impl}_g08_original(sqlite3")
        wrapper=f'''
static inline R2CIPreparedDeliveryResult {impl}(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedGroup *out)
{{
    int entered=r2_g08_begin({kind},source,target,m);
    R2CIPreparedDeliveryResult rc={impl}_g08_original(source,target,m,proof,out);
    if(entered) r2_g08_end(rc,out?out->first:0,out?out->last:0);
    return rc;
}}
'''
        s=once(s,public,wrapper+public)
    s=once(s,'    if(sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;',
        '    if(sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;\n    r2_g08_mark("source_reserved");')
    s=once(s,'    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,1);',
        '    r2_g08_mark("both_reserved_prewrite");\n    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,1);')
    s=once(s,'    int applied=r2_ci_prepared_group_images_span_tx(source,target,m,&g,1,&direct,checked_width);',
        '    r2_g08_mark("typed_replay_preflight");\n    int applied=r2_ci_prepared_group_images_span_tx(source,target,m,&g,1,&direct,checked_width);\n    r2_g08_mark("typed_replay_returned");')
    s=once(s,'    int metadata=r2_ci_prepared_delivery_meta_tx(target,0,&a,&g,&receipt_direct);',
        '    r2_g08_mark("target_receipt_write_before");\n    int metadata=r2_ci_prepared_delivery_meta_tx(target,0,&a,&g,&receipt_direct);')
    s=once(s,'    if(!metadata) metadata=r2_ci_prepared_delivery_meta_tx(target,1,&a,&g,&cursor_direct);',
        '    if(!metadata) {r2_g08_mark("target_cursor_write_before"); metadata=r2_ci_prepared_delivery_meta_tx(target,1,&a,&g,&cursor_direct);}\n    r2_g08_mark("target_metadata_returned");')
    s=once(s,'    if((append_only?r2_ci_prepared_new_receipt_tx(target,m,&a,&g,&verify):',
        '    r2_g08_mark("target_postwrite_independent");\n    if((append_only?r2_ci_prepared_new_receipt_tx(target,m,&a,&g,&verify):')
    s=once(s,'    if(owned && !r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&retained) &&',
        '    r2_g08_mark("target_retained_postwrite");\n    if(owned && !r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&retained) &&')
    s=once(s,'    if(sqlite3_exec(target,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(target)) status=R2_CI_PREPARED_DELIVERY_APPLIED;',
        '    r2_g08_mark("target_commit_before");\n    if(sqlite3_exec(target,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(target)) status=R2_CI_PREPARED_DELIVERY_APPLIED;\n    r2_g08_mark("target_commit_returned");')
    s=once(s,'    if(sqlite3_exec(target,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;',
        '    r2_g08_mark("source_reserved");\n    if(sqlite3_exec(target,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;')
    s=once(s,'    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,2);',
        '    r2_g08_mark("both_reserved_prewrite");\n    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,2);')
    s=once(s,'    int advanced=r2_ci_prepared_delivery_meta_tx(source,2,&a,&g,&direct);',
        '    r2_g08_mark("source_ack_write_before");\n    int advanced=r2_ci_prepared_delivery_meta_tx(source,2,&a,&g,&direct);\n    r2_g08_mark("source_ack_write_returned");')
    s=once(s,'    if(owned_ack) {\n        if(r2_ci_prepared_role_identity_tx',
        '    r2_g08_mark("source_postwrite_independent");\n    if(owned_ack) {\n        if(r2_ci_prepared_role_identity_tx')
    s=once(s,'    if(owned_ack &&\n        !r2_ci_prepared_cut_roles_snapshot_tx',
        '    r2_g08_mark("source_retained_postwrite");\n    if(owned_ack &&\n        !r2_ci_prepared_cut_roles_snapshot_tx')
    s=once(s,'    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) status=R2_CI_PREPARED_DELIVERY_ACKED;',
        '    r2_g08_mark("source_commit_before");\n    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) status=R2_CI_PREPARED_DELIVERY_ACKED;\n    r2_g08_mark("source_commit_returned");')
    needle="done:\n    status=r2_ci_prepared_delivery_finish(source,target,status,&g,out);"
    assert s.count(needle)==2
    s=s.replace(needle,'done:\n    r2_g08_mark("release_before");\n    status=r2_ci_prepared_delivery_finish(source,target,status,&g,out);\n    r2_g08_mark("release_returned");')
    p.write_text(s)

def replay_driver(origin,dest):
    s=read_pinned(origin,DRIVER)
    s=once(s,'    result = {"observer_started_ns": observer.started_ns,',
        '    final_projection = projection_receipt(workspace, require_current=False, verify_current_rows=True)\n'
        '    result = {"final_projection": final_projection, "observer_started_ns": observer.started_ns,')
    # The unmodified observer retains the complete actual request/reply, including
    # the native inventory catalog emitted in the actual model request.
    # Preserve all original assertions, timing and stopping conditions.
    compile(s,str(dest),"exec")
    dest.write_text(s)

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--profile",type=Path)
    p.add_argument("--driver",type=Path)
    p.add_argument("--derived-driver",type=Path)
    a=p.parse_args()
    if a.profile: instrument(a.profile)
    if a.driver:
        assert a.derived_driver
        replay_driver(a.driver,a.derived_driver)

if __name__=="__main__":
    main()
