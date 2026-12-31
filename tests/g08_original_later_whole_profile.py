"""Measurement-only whole-host overlay on exact original G08 source.

Each original body is preserved; renamed implementation plus typed
wrapper. Only the periodic prepared host worker activates the bounded
trace. No SQL, per-call disk I/O, extra source reads or pacing changes.
"""
import argparse
import hashlib
import re
from pathlib import Path

# file, original blob, (function, tag, call arguments, entry detail, exit detail)
SPECS = [
("tests/r2_ci_prepared_host_experiment.h","4c0799ff6127e6dcc13dee595ae0e75f13bb8b7c",[
("r2_layout_host_tick","slice","now","0","(int64_t)g08_rc"),
("r2_layout_host_close","close","","0","0"),
("r2_prepared_host_formation_tick","optional_formation","h,now","0","0"),
("r2_prepared_host_reasoning_tick","optional_reasoning","h,now","0","0")]),
("r2_ci_prepared_scheduler.h","73d276b52fa0f67b95545457ebc65bd829182c1d",[
("r2_ci_prepared_scheduler_step_mode","dispatch","p,s,bounds,read,discovery,native,now,feed_interval,limit,yield,yield_ctx,host_interleave,out","0","out?(int64_t)out->lane:-1"),
("r2_ci_prepared_scheduler_reasoning_input_mode","reason_input","p,s,read,native,yield,yield_ctx,host_policy,model_due,out","model_due","0"),
("r2_ci_prepared_scheduler_reasoning_accept","reason_accept","p,s,in,response,read,native,yield,yield_ctx,out","0","0"),
("r2_ci_prepared_scheduler_formation_input_probed","formation_input","p,s,read,native,yield,yield_ctx,probe,probe_ctx,out,report","0","0"),
("r2_ci_prepared_scheduler_formation_accept","formation_accept","p,s,input,decision,read,native,out","0","0")]),
("r2_ci_prepared_recurrent.h","d31247fa14ddd4721415b8598ad9fac4abcd6160",[
("r2_ci_prepared_recurrent_projection","projection_probe","p,yield,yield_ctx,out","0","0"),
("r2_ci_prepared_recurrent_maintenance_budgeted","queue_maintenance","p,s,read,native,yield,yield_ctx,out,budget","(int64_t)budget","0"),
("r2_ci_prepared_recurrent_dispatch","recurrent","p,s,read,discovery,native,now,limit,yield,yield_ctx,extra_source,out","extra_source","out?(int64_t)out->step.lane:-1")]),
("r2_ci_prepared_concept_selection.h","c74571a737cf1a8a321c084a4152a326d2846b7d",[
("r2_ci_prepared_selection_step","selection_step","p,quota,s,read,native,feedback,yield,yield_context","feedback","0"),
("r2_ci_prepared_selection_begin","selection_begin","p,quota,thread,version,yield,yield_context,out","0","0"),
("r2_ci_prepared_selection_check","selection_check","p,quota,s,finish,out","finish","0")]),
("r2_ci_prepared_source_lane.h","1e1d5bb5f01dc741261d5922d688ba3f0562dd4b",[
("r2_ci_prepared_source_feed","source_feed","p,owner,s,bounds,native,yield,yield_ctx,out","0","0"),
("r2_ci_prepared_source_history","source_history","p,owner,s,read,discovery,native,yield,yield_ctx,out","0","0"),
("r2_ci_prepared_source_recent","source_recent","p,owner,s,bounds,read,discovery,native,yield,yield_ctx,out","0","0")]),
("r2_ci_prepared_knowledge_lane.h","7d40ecc9ac95e6cd57ac5b144ad4c196de169889",[
("r2_ci_prepared_knowledge_lane_next","knowledge_lane","p,quota,cursor,sweep,read,source,yield,yield_context,out","0","0")]),
("r2_ci_prepared_reasoning_input.h","bc9913b24bc211c36da2a509618653e454792dba",[
("r2_ci_prepared_reasoning_input","reason_payload","p,quota,s,read,native,yield,yield_context,out","0","0")]),
("r2_ci_prepared_open.h","e3e08bdb10c906f5dbd6d3c2c278eb694bfddb23",[
("r2_ci_prepared_open_state_owned_using_tx","open_owned","source,target,m,full_history,proof,authenticated_current","full_history","authenticated_current?*authenticated_current:-1"),
("r2_ci_prepared_open_state_proof_checked","open_check","source,target,m,full_history,proof","full_history","0")]),
("r2_ci_prepared_read.h","920c95e53d59eb9e7edec0ff3ae7205ca46e16c4",[
("r2_ci_prepared_read_current_mode","current_read","source,knowledge,m,proof,read,scoped,context,classify_open","classify_open","0")]),
("r2_ci_prepared_source.h","cee144adb1a4e2f4a86bb5a0caa2880b838bc25a",[
("r2_ci_prepared_write_source_proof","source_write","source,target,m,proof,write,context,out","0","0")]),
("r2_ci_prepared_write.h","9368557171dad0f5270854eb46e3f761ab421ff2",[
("r2_ci_prepared_write_current_proof","knowledge_write","source,target,m,proof,write,context","0","0")]),
("r2_ci_prepared_role.h","572801b42acb9395d0fe5dffcb1b52c5e17b0c2f",[
("r2_ci_prepared_catalog_hash_role","catalog","db,out,role","role","0"),
("r2_ci_prepared_role_identity_tx","role","db,m,role,out","role","(!g08_rc && out)?out->after:-1")]),
("r2_ci_prepared_cut.h","7991b69e87598719b02bd32d911b7ff7f28b3cca",[
("r2_ci_prepared_cut_roles_snapshot_tx","role_pair","source,target,m,out","0","0"),
("r2_ci_prepared_cut_phase_hit_tx","phase_hit","source,target,m,p,phase","phase","0"),
("r2_ci_prepared_current_proof_tx","current_proof","source,target,m,p,out","0","0")]),
("r2_ci_prepared_evidence.h","0a99c826cc8538199d84f5476a72dab3242cb331",[
("r2_ci_prepared_evidence_observe_proof_using","evidence_observe","source,target,m,proof,key,read,context,allocate_ref,retry_unavailable,out,payload","allocate_ref","0")]),
("r2_ci_resolve.h","9f069c6bc00ff879a580ba5ab20ab5eeaaa54716",[
("r2_ci_owner_reader","native_read","context,owner,after,through,limit,out","owner","(!g08_rc && out)?(int64_t)out->page.count:-1")]),
("r2_ci_prepared_inventory_native.h","db219572502703cd458c9259dcb57a4a78139943",[
("r2_ci_prepared_inventory_native_step","native_sweep","p,candidate,now,read,native,yield,yield_ctx,out","0","0")]),
("r2_ci_prepared_concept_refresh.h","aa77cae8b2b75402051237ec3705d2ee7b5f471f",[
("r2_ci_prepared_concept_step","concept_native_step","p,r,read,context,feedback,yield,yield_context","feedback","0"),
("r2_ci_prepared_concept_payload_observe","concept_payload_observe","p,r,position,read,context,out","0","0")]),
("r2_ci_prepared_extended_lane.h","5dddc865ff03736ff65276375bb9afe96b520760",[
("r2_ci_prepared_extended_lane_next","extended_lane","p,quota,flight,read,native,yield,yield_context,receipt","0","0")]),
("r2_ci_prepared_maintenance_visit.h","5d51c588b8eff7a60477179a920d13319cf8b5be",[
("r2_ci_prepared_maintenance_next","semantic_maintenance","p,quota,visits,lane,now,read,native,yield,yield_ctx,out","lane","0")]),
("r2_ci_prepared_delivery.h","b7d85e960bcaad299614cfbc5f679701029aaba4",[
("r2_ci_prepared_project_next_proof","publication","source,target,m,proof,out","0","0"),
("r2_ci_prepared_ack_next_proof","ack","source,target,m,proof,out","0","0")]),
("r2_ci_prepared_concept_discovery.h","899c6b70d632de55ac391df58373b7aa8b3624d6",[
("r2_ci_prepared_concept_discovery","concept_discovery","p,quota,scan,limit,yield,yield_ctx,out,fault","0","0")]),
("r2.c","ab19d9a84257fc16ee561535a0ecb0016be6abe3",[
("r2_cognitive_turn_discovery","native_discovery","opaque,owner,after,through,limit,out","owner","(!g08_rc && out)?(int64_t)out->page.count:-1")]),
]

SUPPORT = r'''
#ifndef G08_WHOLE_TRACE_SUPPORT_H
#define G08_WHOLE_TRACE_SUPPORT_H
#include <stdint.h>
#include <inttypes.h>
#include <time.h>
#include <stdlib.h>
#include <stdio.h>
/* Single original scheduler worker, TLS not shared across owners.
 * Allocate before first slice; no per-scope allocation or disk output.
 * Trace only times/return dispositions, never native payload. */
typedef struct {
    const char *tag;
    uint32_t parent;
    int64_t detail,rc,extra,extra2;
    uint64_t w0,w1,c0,c1;
} G08WholeEvent;
enum {G08_WHOLE_LIMIT=262144};
static _Thread_local struct {
    G08WholeEvent *events;
    uint32_t n,top,roots,overflow,invalid,clock_error;
    int active,allocated;
} g08_whole;
static inline uint64_t g08_whole_clock(clockid_t clock)
{
    struct timespec t;
    if(clock_gettime(clock,&t)) {g08_whole.clock_error++;return 0;}
    return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
}
static inline void g08_whole_root_on(void)
{
    if(g08_whole.active || g08_whole.top) {g08_whole.invalid++;return;}
    if(!g08_whole.allocated) {
        g08_whole.allocated=1;
        g08_whole.events=calloc(G08_WHOLE_LIMIT,sizeof(G08WholeEvent));
    }
    if(!g08_whole.events) {g08_whole.invalid++;return;}
    g08_whole.roots++;g08_whole.active=1;
}
static inline void g08_whole_root_off(void)
{
    if(g08_whole.top) g08_whole.invalid++;
    g08_whole.active=0;
}
static inline uint32_t g08_whole_enter(const char *tag,int64_t detail)
{
    if(!g08_whole.active) return 0;
    if(g08_whole.n==G08_WHOLE_LIMIT) {g08_whole.overflow++;return 0;}
    uint32_t id=++g08_whole.n;
    G08WholeEvent *e=&g08_whole.events[id-1];
    e->tag=tag;e->parent=g08_whole.top;e->detail=detail;g08_whole.top=id;
    e->w0=g08_whole_clock(CLOCK_MONOTONIC);e->c0=g08_whole_clock(CLOCK_THREAD_CPUTIME_ID);
    return id;
}
static inline void g08_whole_leave(uint32_t id,int64_t rc,int64_t extra,int64_t extra2)
{
    if(!id) return;
    uint64_t c1=g08_whole_clock(CLOCK_THREAD_CPUTIME_ID),w1=g08_whole_clock(CLOCK_MONOTONIC);
    if(id!=g08_whole.top || id>g08_whole.n) {g08_whole.invalid++;return;}
    G08WholeEvent *e=&g08_whole.events[id-1];
    e->c1=c1;e->w1=w1;e->rc=rc;e->extra=extra;e->extra2=extra2;
    g08_whole.top=e->parent;
}
static inline void g08_whole_dump(void)
{
    const char *path=getenv("G08_WHOLE_TRACE_PATH");
    if(path && *path) {
        FILE *f=fopen(path,"wx");
        if(f) {
            fprintf(f,"G08WHOLE1\t%u\t%u\t%u\t%u\t%u\t%u\n",g08_whole.n,g08_whole.roots,
                g08_whole.overflow,g08_whole.invalid,g08_whole.clock_error,g08_whole.top);
            for(uint32_t i=0;i<g08_whole.n;i++) {
                const G08WholeEvent *e=&g08_whole.events[i];
                fprintf(f,"%u\t%u\t%s\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\n",
                    i+1,e->parent,e->tag,e->detail,e->rc,e->extra,e->extra2,e->w0,e->w1,e->c0,e->c1);
            }
            if(fclose(f)) fprintf(stderr,"[G08 whole] trace close failed\n");
        } else fprintf(stderr,"[G08 whole] trace open failed\n");
    }
    free(g08_whole.events);g08_whole.events=NULL;
}
#endif
'''

def gitblob(data):
    return hashlib.sha1(b"blob "+str(len(data)).encode()+b"\0"+data).hexdigest()

def once(text,before,after):
    assert text.count(before)==1, (before,text.count(before))
    return text.replace(before,after,1)

def wrap(s, spec):
    name,tag,args,detail,extra=spec
    pattern=r"^static (?:inline )?([A-Za-z_][A-Za-z0-9_]*) "+name+r"\("
    matches=list(re.finditer(pattern,s,re.M))
    assert len(matches)==1, (name,len(matches))
    m=matches[0]
    start=m.start()
    op=s.index("{",start)
    end=s.index("\n}",op)+2
    signature=s[start:op].rstrip()
    # Validate the exact complete original body (strip comments/literals
    # before counting braces). Never patch a guessed line boundary.
    masked=re.sub(r'/\*[\s\S]*?\*/|//[^\n]*|"(?:\\[\s\S]|[^"\\])*"|\'(?:\\[\s\S]|[^\'\\])*\'',"",s[op:end])
    depth=0
    for i,c in enumerate(masked):
        if c=="{": depth+=1
        elif c=="}": depth-=1
        assert depth>0 or i==len(masked)-1, (name,i,depth)
    assert depth==0 and s[end-1]=="}"
    impl=name+"_g08_original"
    renamed=signature.replace(name,impl,1)
    if tag=="close":
        assert m.group(1)=="void"
        body="{\n    "+impl+"("+args+");\n    g08_whole_dump();\n}"
    else:
        pre="    g08_whole_root_on();\n" if tag=="slice" else ""
        post="    g08_whole_root_off();\n" if tag=="slice" else ""
        extra2="out?(int64_t)out->recurrent.step.lane:-1" if tag=="dispatch" else "0"
        body=("{\n"+pre+'    uint32_t g08_id=g08_whole_enter("'+tag+'",(int64_t)('+detail+'));\n'
            +"    "+m.group(1)+" g08_rc="+impl+"("+args+");\n"
            +"    g08_whole_leave(g08_id,(int64_t)g08_rc,(int64_t)("+extra+"),(int64_t)("+extra2+"));\n"
            +post+"    return g08_rc;\n}")
    return s[:start]+renamed+s[start+len(signature):end]+"\n"+signature+"\n"+body+"\n"+s[end:]

def main(root):
    for name,pin,items in SPECS:
        p=root/name
        data=p.read_bytes()
        assert gitblob(data)==pin, (name,gitblob(data),pin)
        s=data.decode("utf-8")
        for spec in items:
            s=wrap(s,spec)
        if name=="r2.c":
            s=once(s,"#define _XOPEN_SOURCE 700\n","#define _XOPEN_SOURCE 700\n#include \"tests/g08_whole_trace_support.h\"\n")
        if name=="tests/r2_ci_prepared_host_experiment.h":
            for tag,call in (("formation_model","r2_model_generate(R2_CI_FORMATION_SYSTEM,data,predict)"),
                             ("reason_model","r2_model_generate(R2_CI_REASONING_SYSTEM,in.json,predict)")):
                old="    char *answer="+call+";"
                new='    uint32_t g08_model_id=g08_whole_enter("'+tag+'",0);\n'+old+'\n    g08_whole_leave(g08_model_id,answer!=NULL,0,0);'
                s=once(s,old,new)
        p.write_bytes(s.encode("utf-8"))
    (root/"tests/g08_whole_trace_support.h").write_text(SUPPORT)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("source",type=Path)
    main(p.parse_args().source)
