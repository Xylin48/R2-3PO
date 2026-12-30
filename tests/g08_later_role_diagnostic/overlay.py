"""Exact original control measurement overlay. Source changes only in disposable checkout."""
from pathlib import Path
import argparse, hashlib, json

PINS={"r2_ci_prepared_role.h":"572801b42acb9395d0fe5dffcb1b52c5e17b0c2f","r2_ci_prepared_delivery.h":"b7d85e960bcaad299614cfbc5f679701029aaba4","r2_ci_prepared_apply.h":"b94b813354cd8d98f2c20f787c3c99387a9e3b2c","r2_ci_prepared_evidence.h":"0a99c826cc8538199d84f5476a72dab3242cb331","r2.c":"ab19d9a84257fc16ee561535a0ecb0016be6abe3","tests/r2_ci_prepared_host_experiment.h":"4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c"}
def blob(b): return hashlib.sha1(f"blob {len(b)}\0".encode()+b).hexdigest()
def once(s,a,b):
    assert s.count(a)==1, (a,s.count(a));return s.replace(a,b,1)
def overlay(root,header,smoke=False):
    paths=dict(PINS)
    if smoke: paths['r2_ci_prepared_evidence.h']='35bf99b73f7f6139b51c5c9089037f41a2c99b32'
    originals={p:(root/p).read_bytes() for p in paths}
    assert {p:blob(b) for p,b in originals.items()}==paths
    t={p:b.decode() for p,b in originals.items()}
    p='r2_ci_prepared_role.h';s=t[p]
    s=once(s,'#include <openssl/evp.h>','#include <openssl/evp.h>\n#include "g08_later_role_trace.h"')
    anchor='static inline int r2_ci_prepared_catalog_hash(sqlite3 *db,unsigned char out[32])'
    s=once(s,anchor,'''static inline int g08_catalog_role(sqlite3 *db,unsigned char out[32],int role,const char *file,const char *func,int line)
{
    if(!g08_trace) return r2_ci_prepared_catalog_hash_role(db,out,role);
    uint64_t w=g08_clock(CLOCK_MONOTONIC),c=g08_clock(CLOCK_THREAD_CPUTIME_ID);
    int rc=r2_ci_prepared_catalog_hash_role(db,out,role);
    uint64_t ce=g08_clock(CLOCK_THREAD_CPUTIME_ID),we=g08_clock(CLOCK_MONOTONIC);
    if(g08_in_role) {g08_cat_cpu+=ce-c;g08_cat_wall+=we-w;g08_cat_calls++;}
    else {G08Row r=g08_begin("standalone-catalog",file,func,line,db,role);r.cat_cpu=ce-c;r.cat_wall=we-w;r.cat_calls=1;r.rc=rc;
        r.wall0=w;r.wall1=we;r.cpu0=c;r.cpu1=ce;r.txn1=r.txn0;r.changes1=r.changes0;g08_emit(r);}
    return rc;
}
#define r2_ci_prepared_catalog_hash_role(db,out,role) g08_catalog_role((db),(out),(role),G08_SITE)
'''+anchor)
    assert s.endswith('#endif\n')
    s=s[:-len('#endif\n')]+'''static inline int g08_role(sqlite3 *db,const R2CIPreparedManifest *m,int role,R2CIPreparedCursor *out,const char *file,const char *func,int line)
{
    if(!g08_trace) return r2_ci_prepared_role_identity_tx(db,m,role,out);
    if(g08_in_role) atomic_fetch_add_explicit(&g08_errors,1,memory_order_relaxed);
    g08_in_role++;g08_cat_cpu=0;g08_cat_wall=0;g08_cat_calls=0;
    G08Row r=g08_begin("role",file,func,line,db,role);
    int rc=r2_ci_prepared_role_identity_tx(db,m,role,out);
    r.cat_cpu=g08_cat_cpu;r.cat_wall=g08_cat_wall;r.cat_calls=g08_cat_calls;
    if(!rc && out) r.cursor=out->after;
    g08_end(&r,rc,db);g08_in_role--;return rc;
}
#define r2_ci_prepared_role_identity_tx(db,m,role,out) g08_role((db),(m),(role),(out),G08_SITE)
#endif
''';t[p]=s
    p='r2_ci_prepared_delivery.h';s=t[p]
    for name,op in [('project',1),('ack',2)]:
        full=f'r2_ci_prepared_{name}_next_proof';sig='static inline R2CIPreparedDeliveryResult '+full+'('
        s=once(s,sig,'static inline R2CIPreparedDeliveryResult '+full+'_body(')
        a=f'static inline R2CIPreparedDeliveryResult r2_ci_prepared_{name}_next(sqlite3 *source,sqlite3 *target,'
        s=once(s,a,f'''static inline R2CIPreparedDeliveryResult {full}(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedGroup *out)
{{
    if(!g08_trace) return {full}_body(source,target,m,proof,out);
    G08Context saved=g08_ctx;if(saved.scope) atomic_fetch_add_explicit(&g08_errors,1,memory_order_relaxed);
    g08_ctx.scope=g08_id();g08_ctx.operation={op};g08_ctx.phase="entry";g08_ctx.first=0;g08_ctx.last=0;
    G08Row r=g08_begin("delivery",G08_SITE,source,-1);r.other=(uintptr_t)target;
    R2CIPreparedDeliveryResult rc={full}_body(source,target,m,proof,out);
    if(out && rc>0) {{r.first=out->first;r.last=out->last;}}
    r.other_txn=target?sqlite3_txn_state(target,"main"):-1;r.other_changes=target?sqlite3_total_changes64(target):-1;
    g08_end(&r,(int)rc,source);g08_ctx=saved;return rc;
}}
'''+a)
    s=once(s,'    if(sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;','    if(g08_exec(source,"BEGIN IMMEDIATE;","source-begin",G08_SITE)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;\n    g08_mark("source-reserved",source,target,0,0,G08_SITE);')
    s=once(s,'    int blocked=0,reserved=sqlite3_exec(target,"BEGIN IMMEDIATE;",NULL,NULL,NULL);','    int blocked=0,reserved=g08_exec(target,"BEGIN IMMEDIATE;","target-begin",G08_SITE);')
    s=once(s,'    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,1);','    g08_mark("both-reserved",source,target,0,0,G08_SITE);\n    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,1);')
    s=once(s,'    int applied=r2_ci_prepared_group_images_span_tx(source,target,m,&g,1,&direct,checked_width);','    g08_mark("pre-replay",target,source,g.first,g.last,G08_SITE);\n    int applied=r2_ci_prepared_group_images_span_tx(source,target,m,&g,1,&direct,checked_width);\n    g08_mark("replay-returned",target,source,g.first,g.last,G08_SITE);')
    s=once(s,'    int metadata=r2_ci_prepared_delivery_meta_tx(target,0,&a,&g,&receipt_direct);\n    if(!metadata) metadata=r2_ci_prepared_delivery_meta_tx(target,1,&a,&g,&cursor_direct);','    g08_mark("receipt-write",target,source,g.first,g.last,G08_SITE);\n    int metadata=r2_ci_prepared_delivery_meta_tx(target,0,&a,&g,&receipt_direct);\n    if(!metadata) {g08_mark("cursor-write",target,source,g.first,g.last,G08_SITE);metadata=r2_ci_prepared_delivery_meta_tx(target,1,&a,&g,&cursor_direct);}\n    g08_mark("post-meta",target,source,g.first,g.last,G08_SITE);')
    s=once(s,'    if(sqlite3_exec(target,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(target)) status=R2_CI_PREPARED_DELIVERY_APPLIED;','    g08_mark("commit",target,source,g.first,g.last,G08_SITE);\n    if(g08_exec(target,"COMMIT;","target-commit",G08_SITE)==SQLITE_OK && sqlite3_get_autocommit(target)) status=R2_CI_PREPARED_DELIVERY_APPLIED;')
    s=once(s,'        sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;','        g08_exec(source,"BEGIN IMMEDIATE;","source-begin",G08_SITE)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;\n    g08_mark("source-reserved",source,target,0,0,G08_SITE);')
    s=once(s,'    if(sqlite3_exec(target,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;\n    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,2);','    if(g08_exec(target,"BEGIN;","target-begin",G08_SITE)!=SQLITE_OK) goto done;\n    g08_mark("both-reserved",source,target,0,0,G08_SITE);\n    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,2);')
    s=once(s,'    int advanced=r2_ci_prepared_delivery_meta_tx(source,2,&a,&g,&direct);','    g08_mark("ack-write",source,target,g.first,g.last,G08_SITE);\n    int advanced=r2_ci_prepared_delivery_meta_tx(source,2,&a,&g,&direct);\n    g08_mark("post-ack",source,target,g.first,g.last,G08_SITE);')
    s=once(s,'    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) status=R2_CI_PREPARED_DELIVERY_ACKED;','    g08_mark("commit",source,target,g.first,g.last,G08_SITE);\n    if(g08_exec(source,"COMMIT;","source-commit",G08_SITE)==SQLITE_OK && sqlite3_get_autocommit(source)) status=R2_CI_PREPARED_DELIVERY_ACKED;')
    assert s.count('    status=r2_ci_prepared_delivery_finish(source,target,status,&g,out);')==2
    s=s.replace('    status=r2_ci_prepared_delivery_finish(source,target,status,&g,out);','    g08_mark("release",source,target,g.first,g.last,G08_SITE);\n    status=r2_ci_prepared_delivery_finish(source,target,status,&g,out);')
    t[p]=s
    p='r2_ci_prepared_apply.h';s=t[p]
    s=once(s,'    if(apply && sqlite3_create_function_v2(target,"r2_ci_apply_projection_v1",0,SQLITE_UTF8,NULL,r2_ci_prepared_mirror_gate,NULL,NULL,NULL)!=SQLITE_OK) return -1;', '    if(apply && g08_ctx.operation==1) g08_mark("typed-mutate",target,source,group.first,group.last,G08_SITE);\n    if(apply && sqlite3_create_function_v2(target,"r2_ci_apply_projection_v1",0,SQLITE_UTF8,NULL,r2_ci_prepared_mirror_gate,NULL,NULL,NULL)!=SQLITE_OK) return -1;')
    t[p]=s
    p='r2_ci_prepared_evidence.h';s=t[p];a='r2_ci_prepared_evidence_observe_proof_using('
    s=once(s,'static inline R2CIPreparedEvidenceStatus '+a,'static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe_proof_using_body(')
    s=once(s,'    R2CIPreparedSourceResult written=r2_ci_prepared_write_source_proof(source,target,m,proof,r2_ci_prepared_evidence_apply,&plan,&group);','    g08_ctx.obs_phase="source-write";G08Row source_span=g08_begin("source-write",G08_SITE,source,-1);\n    R2CIPreparedSourceResult written=r2_ci_prepared_write_source_proof(source,target,m,proof,r2_ci_prepared_evidence_apply,&plan,&group);\n    source_span.first=group.first;source_span.last=group.last;g08_end(&source_span,(int)written,source);g08_ctx.obs_phase="delivery-confirm";')
    a='static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe_using('
    s=once(s,a,'''static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe_proof_using(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2EvidenceKey *key,R2CISourceReader read,void *context,
    int allocate_ref,int retry_unavailable,R2CIPreparedEvidence *out,R2EvidenceScopedPage *payload)
{
    if(!g08_trace) return r2_ci_prepared_evidence_observe_proof_using_body(source,target,m,proof,key,read,context,allocate_ref,retry_unavailable,out,payload);
    G08Context saved=g08_ctx;g08_ctx.obs=g08_id();g08_ctx.obs_phase="native-prepare";g08_ctx.key=key?key->id:0;
    G08Row r=g08_begin("observation",G08_SITE,source,key?(int)key->owner:-1);r.other=(uintptr_t)target;
    r.extra1=allocate_ref;r.extra2=retry_unavailable;
    R2CIPreparedEvidenceStatus rc=r2_ci_prepared_evidence_observe_proof_using_body(source,target,m,proof,key,read,context,allocate_ref,retry_unavailable,out,payload);
    g08_end(&r,(int)rc,source);g08_ctx=saved;return rc;
}
'''+a);t[p]=s
    p='r2.c';s=t[p]
    s=once(s,'int main(void)\n{','int main(void)\n{\n#ifdef R2_TEST_PREPARED_LAYOUT\n    if(g08_init()) return 1;\n#endif')
    s=once(s,'        const unsigned waited_ms = cognitive_pause_ms;\n        cognitive_pause_ms = R2_CI_IDLE_PAUSE_MS;','        const unsigned waited_ms = cognitive_pause_ms;\n        cognitive_pause_ms = R2_CI_IDLE_PAUSE_MS;\n#ifdef R2_TEST_PREPARED_LAYOUT\n        G08Row g08_sleep=g08_begin("sleep",G08_SITE,NULL,-1);\n#endif')
    s=once(s,'            (void)nanosleep(&pause, NULL);\n        }\n#else\n        sleep(1);','            (void)nanosleep(&pause, NULL);\n        }\n#ifdef R2_TEST_PREPARED_LAYOUT\n        g08_sleep.extra1=waited_ms;g08_end(&g08_sleep,0,NULL);\n#endif\n#else\n        sleep(1);');t[p]=s
    p='tests/r2_ci_prepared_host_experiment.h';s=t[p]
    s=once(s,'static unsigned r2_layout_host_tick(uint64_t now)','static unsigned r2_layout_host_tick_body(uint64_t now)')
    a='        R2CIPreparedTickStatus status=r2_ci_prepared_scheduler_step_mode(&h->placement,&h->scheduler,\n            r2_cognitive_scheduler_bounds,r2_ci_owner_reader,r2_cognitive_turn_discovery,NULL,\n            (int64_t)wall,30,2,r2_cognitive_scheduler_yield,NULL,h->reasoning,&report);'
    s=once(s,a,'        g08_ctx.dispatch=g08_id();G08Row g08_dispatch=g08_begin("dispatch",G08_SITE,NULL,-1);\n'+a+'\n        g08_dispatch.extra1=report.lane;g08_dispatch.extra2=report.recurrent.step.lane;g08_dispatch.extra3=report.recurrent.concept;\n        g08_end(&g08_dispatch,(int)status,NULL);g08_ctx.dispatch=0;')
    a='static void r2_layout_host_close(void)';s=once(s,a,'''static unsigned r2_layout_host_tick(uint64_t now)
{
    G08Context saved=g08_ctx;g08_ctx.tick=g08_id();G08Row r=g08_begin("tick",G08_SITE,NULL,-1);
    unsigned pause=r2_layout_host_tick_body(now);r.extra1=pause;g08_end(&r,0,NULL);g08_ctx=saved;return pause;
}
'''+a)
    a='    char *answer=r2_model_generate(R2_CI_REASONING_SYSTEM,in.json,predict);'
    s=once(s,a,'''    G08Row g08_offer=g08_begin("reasoning-request",G08_SITE,NULL,-1);
    g08_offer.first=in.thread;g08_offer.last=in.version;g08_offer.extra1=in.review.inventory.complete;
    g08_offer.extra2=in.review.inventory.boundary.epoch;g08_offer.extra3=in.review.native_inventory.phase;
    g08_offer.cursor=in.review.native_inventory.visited;g08_offer.key=in.review.native_inventory.current;
    g08_offer.other_changes=in.review.native_inventory.current_text;g08_end(&g08_offer,0,NULL);
'''+a);t[p]=s
    assert not (root/'g08_later_role_trace.h').exists()
    for p,s in t.items(): (root/p).write_bytes(s.encode())
    (root/'g08_later_role_trace.h').write_bytes(header.read_bytes())
    return {p:{'before':blob(originals[p]),'after':blob((root/p).read_bytes())} for p in paths}|{'g08_later_role_trace.h':{'after':blob(header.read_bytes())}}
if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('root',type=Path);parser.add_argument('--base-smoke',action='store_true');args=parser.parse_args()
    print(json.dumps(overlay(args.root,Path(__file__).with_name('g08_later_role_trace.h'),args.base_smoke),sort_keys=True,indent=2))
