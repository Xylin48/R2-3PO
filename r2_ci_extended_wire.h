#ifndef R2_CI_EXTENDED_WIRE_H
#define R2_CI_EXTENDED_WIRE_H
#include "r2_ci_extended_manifest.h"

/* Version one encodes nonnegative integers in network byte order and strings
 * with a length prefix. Capacity is per record, independent of history size.
 * Never serialize padding, enum widths, or process addresses. */
typedef struct {
    unsigned char bytes[2048];
    size_t at,limit;
    int reading;
} R2CIExtendedWire;

static inline int r2_ci_wire_bytes(R2CIExtendedWire *w,void *value,size_t n)
{
    if(w->at>w->limit || n>w->limit-w->at || w->limit>sizeof(w->bytes)) return -1;
    if(w->reading) memcpy(value,w->bytes+w->at,n);
    else memcpy(w->bytes+w->at,value,n);
    w->at+=n;
    return 0;
}

static inline int r2_ci_wire_number(R2CIExtendedWire *w,int64_t *value)
{
    unsigned char bytes[8]={0};
    uint64_t n=w->reading?0:(uint64_t)*value;
    if(n>INT64_MAX) return -1;
    if(!w->reading) for(int i=7;i>=0;i--) {bytes[i]=(unsigned char)n;n>>=8;}
    if(r2_ci_wire_bytes(w,bytes,sizeof(bytes))) return -1;
    if(w->reading) {
        for(size_t i=0;i<sizeof(bytes);i++) n=(n<<8)|bytes[i];
        if(n>INT64_MAX) return -1;
        *value=(int64_t)n;
    }
    return 0;
}

static inline int r2_ci_wire_text(R2CIExtendedWire *w,char *value,size_t capacity)
{
    int64_t n=0;
    if(!w->reading) {
        const char *end=memchr(value,0,capacity);
        if(!end) return -1;
        n=end-value;
    }
    if(r2_ci_wire_number(w,&n) || (uint64_t)n>=capacity ||
        r2_ci_wire_bytes(w,value,(size_t)n) || memchr(value,0,(size_t)n)) return -1;
    if(w->reading) value[n]=0;
    return r2_input_is_utf8(value)?0:-1;
}

#define R2_W_NUMBER(v) if(r2_ci_wire_number(w,&(v))) return -1
#define R2_W_SMALL(v,maxval) do { int64_t field=w->reading?0:(int64_t)(v); \
    if(r2_ci_wire_number(w,&field) || field>(maxval)) return -1; \
    if(w->reading) (v)=field; } while(0)
#define R2_W_BYTES(v) if(r2_ci_wire_bytes(w,(v),sizeof(v))) return -1
#define R2_W_TEXT(v) if(r2_ci_wire_text(w,(v),sizeof(v))) return -1

static inline int r2_ci_wire_header(R2CIExtendedWire *w,R2CIExtendedManifest *m)
{
    R2CIExtendedProgress *p=&m->assessment;
    R2CIExtendedSession *s=&p->session;
    R2_W_BYTES(m->workspace.bytes);
    R2_W_NUMBER(s->thread);R2_W_NUMBER(s->start);R2_W_NUMBER(s->candidate);
    R2_W_NUMBER(s->epoch);R2_W_NUMBER(s->total);
    R2_W_BYTES(s->target.bytes);R2_W_BYTES(s->journal.bytes);
    R2_W_BYTES(s->review);R2_W_BYTES(s->inventory);R2_W_BYTES(s->seed);
    R2_W_NUMBER(p->done);R2_W_NUMBER(p->after);R2_W_NUMBER(p->last_receipt);R2_W_NUMBER(p->last_version);
    /* Traversal bookkeeping is local. Neither gaps nor explicit
       deferrals may disappear across the version-one wire boundary. */
    if(!w->reading && (p->gaps || p->deferred || p->done!=s->total)) return -1;
    R2_W_BYTES(p->chain);R2_W_NUMBER(m->sources);
    R2_W_NUMBER(m->classified_through);R2_W_NUMBER(m->cue_through);
    R2_W_NUMBER(m->subject);R2_W_NUMBER(m->object);R2_W_NUMBER(m->synthesis_receipt);
    R2_W_NUMBER(m->synthesis_version);R2_W_BYTES(m->synthesis);R2_W_BYTES(m->audit);
    R2_W_TEXT(m->predicate);R2_W_TEXT(m->scope);R2_W_BYTES(m->digest);
    return 0;
}

static inline int r2_ci_wire_key(R2CIExtendedWire *w,R2EvidenceKey *k)
{
    R2_W_BYTES(k->generation.bytes);R2_W_SMALL(k->owner,INT_MAX);R2_W_NUMBER(k->id);
    return 0;
}

static inline int r2_ci_wire_revision(R2CIExtendedWire *w,R2CIRevision *r)
{
    if(r2_ci_wire_key(w,&r->key)) return -1;
    R2_W_NUMBER(r->observation);R2_W_NUMBER(r->revision);
    R2_W_SMALL(r->status,INT_MAX);R2_W_SMALL(r->known,INT_MAX);R2_W_BYTES(r->digest);
    return 0;
}

static inline int r2_ci_wire_assessment(R2CIExtendedWire *w,R2CIExtendedAssessment *a)
{
    R2_W_NUMBER(a->ordinal);R2_W_NUMBER(a->ref);R2_W_NUMBER(a->receipt);R2_W_NUMBER(a->version);
    R2_W_SMALL(a->slot,3);R2_W_SMALL(a->kind,4);
    if(r2_ci_wire_revision(w,&a->source)) return -1;
    R2_W_TEXT(a->note);R2_W_BYTES(a->prior);R2_W_BYTES(a->chain);
    return 0;
}

static inline int r2_ci_wire_page(R2CIExtendedWire *w,R2CIExtendedSynthesis *p)
{
    R2_W_NUMBER(p->receipt);R2_W_NUMBER(p->version);R2_W_NUMBER(p->from);
    R2_W_NUMBER(p->through);R2_W_NUMBER(p->prior_receipt);
    R2_W_BYTES(p->prior);R2_W_BYTES(p->assessment_before);R2_W_BYTES(p->assessment_after);
    R2_W_BYTES(p->chain);R2_W_TEXT(p->note);
    return 0;
}

static inline int r2_ci_wire_frame(R2CIExtendedWire *w,R2CIExtendedFrame *f)
{
    R2_W_SMALL(f->kind,R2_CI_MANIFEST_SYNTHESIS);
    if(f->kind==R2_CI_MANIFEST_SOURCE) {
        R2CIInventoryItem *item=&f->data.source.item;
        R2_W_NUMBER(item->ref);R2_W_SMALL(item->roles,31);
        if(r2_ci_wire_key(w,&item->key) || r2_ci_wire_revision(w,&f->data.source.observed)) return -1;
        if(item->key.owner==R2_EVIDENCE_LIFE_LOG && r2_ci_wire_assessment(w,&f->data.source.assessment)) return -1;
    } else if(f->kind!=R2_CI_MANIFEST_SYNTHESIS || r2_ci_wire_page(w,&f->data.synthesis)) return -1;
    R2_W_BYTES(f->digest);
    return 0;
}

/* The latest checkpoint is replaceable, separate from the immutable frame rows. */
static inline int r2_ci_wire_cursor(R2CIExtendedWire *w,R2CIExtendedManifestCursor *c)
{
    R2_W_NUMBER(c->visited);R2_W_NUMBER(c->ref);R2_W_NUMBER(c->roots);
    R2_W_NUMBER(c->support);R2_W_NUMBER(c->later_support);R2_W_SMALL(c->disputed,1);
    R2_W_SMALL(c->subject_seen,1);R2_W_SMALL(c->object_seen,1);R2_W_BYTES(c->digest);
    if(r2_ci_wire_assessment(w,&c->assessment) || r2_ci_wire_page(w,&c->page)) return -1;
    return 0;
}
static inline int r2_ci_extended_operation_hash(const R2EvidenceGeneration *workspace,int64_t receipt,
    int64_t version,const unsigned char seal[32],const char *note,const R2CIRevision *sources,
    size_t count,unsigned char digest[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char tag[]="R2CI-extended-adopt-v1";
    unsigned int len=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 && r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,workspace->bytes,16) && r2_ci_digest_u64(ctx,(uint64_t)receipt) &&
        r2_ci_digest_u64(ctx,(uint64_t)version) && r2_ci_concept_hash_bytes(ctx,seal,32) &&
        r2_ci_concept_hash_bytes(ctx,note,strlen(note)) && r2_ci_digest_u64(ctx,count);
    for(size_t i=0;ok && i<count;i++) {
        R2CIRevision source=sources[i];R2CIExtendedWire wire={.limit=sizeof(wire.bytes)};
        ok=!r2_ci_wire_revision(&wire,&source) && r2_ci_concept_hash_bytes(ctx,wire.bytes,wire.at);
    }
    ok=ok && EVP_DigestFinal_ex(ctx,digest,&len)==1 && len==32;
    EVP_MD_CTX_free(ctx);
    return ok?0:-1;
}

#undef R2_W_NUMBER
#undef R2_W_SMALL
#undef R2_W_BYTES
#undef R2_W_TEXT
#endif
