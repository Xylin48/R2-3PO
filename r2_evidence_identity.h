#ifndef R2_EVIDENCE_IDENTITY_H
#define R2_EVIDENCE_IDENTITY_H

#include "r2_evidence.h"
#include <string.h>

#define R2_EVIDENCE_GENERATION_BYTES 16

typedef struct R2EvidenceGeneration {
    unsigned char bytes[R2_EVIDENCE_GENERATION_BYTES];
} R2EvidenceGeneration;

typedef struct {
    R2EvidenceGeneration generation;
    R2EvidenceOwner owner;
    int64_t id;
} R2EvidenceKey;

/* Explicit native links, not proof of endpoint existence or equivalence. */
typedef enum {
    R2_EVIDENCE_REF_RELATED_EVENT = 1,
    R2_EVIDENCE_REF_DIARY_LOG,
    R2_EVIDENCE_REF_VISUAL_LOG,
    R2_EVIDENCE_REF_INDEXED_EVENT,
    R2_EVIDENCE_REF_INDEX_DIARY,
    R2_EVIDENCE_REF_REFLECTION_DIARY,
    R2_EVIDENCE_REF_EDGE_FROM,
    R2_EVIDENCE_REF_EDGE_TO,
    R2_EVIDENCE_REF_ACTIVITY_START,
    R2_EVIDENCE_REF_ACTIVITY_END
} R2EvidenceRefRole;

typedef struct {
    R2EvidenceOwner owner;
    int64_t id;
    R2EvidenceRefRole role;
} R2EvidenceNativeRef;

typedef struct {
    R2EvidenceNativeRef refs[3];
    size_t count;
} R2EvidenceNativeRefs;

static inline size_t r2_evidence_field_count(R2EvidenceOwner owner)
{
    switch (owner) {
        case R2_EVIDENCE_MEMORY: return R2_EVIDENCE_MEMORY_FIELDS;
        case R2_EVIDENCE_LIFE_LOG: return R2_EVIDENCE_LOG_FIELDS;
        case R2_EVIDENCE_DIARY: return R2_EVIDENCE_DIARY_FIELDS;
        case R2_EVIDENCE_VISUAL: return R2_EVIDENCE_VISUAL_FIELDS;
        case R2_EVIDENCE_SENSORY_INDEX: return R2_EVIDENCE_SENSORY_FIELDS;
        case R2_EVIDENCE_LIFE_LINK: return R2_EVIDENCE_LINK_FIELDS;
        case R2_EVIDENCE_ACTIVITY: return R2_EVIDENCE_ACTIVITY_FIELDS;
        default: return 0;
    }
}

static inline int r2_evidence_generation_valid(const R2EvidenceGeneration *g)
{
    if (!g) return 0;
    for (size_t i = 0; i < sizeof(g->bytes); ++i)
        if (g->bytes[i]) return 1;
    return 0;
}

static inline int r2_evidence_key_valid(const R2EvidenceKey *key)
{
    return key && key->id > 0 && r2_evidence_field_count(key->owner) &&
        r2_evidence_generation_valid(&key->generation);
}

static inline int r2_evidence_key_equal(const R2EvidenceKey *a,
                                        const R2EvidenceKey *b)
{
    return r2_evidence_key_valid(a) && r2_evidence_key_valid(b) &&
        a->owner == b->owner && a->id == b->id &&
        !memcmp(a->generation.bytes, b->generation.bytes,
                R2_EVIDENCE_GENERATION_BYTES);
}

static inline int r2_evidence_record_valid(const R2EvidenceRecord *r)
{
    if (!r || r->id <= 0 || !r2_evidence_field_count(r->owner) ||
        r->field_count != r2_evidence_field_count(r->owner)) return 0;
    for (size_t i = 0; i < r->field_count; ++i) {
        const R2EvidenceField *f = &r->fields[i];
        switch (f->type) {
            case R2_EVIDENCE_NULL:
            case R2_EVIDENCE_INTEGER:
            case R2_EVIDENCE_REAL:
                if (f->bytes || f->length) return 0;
                break;
            case R2_EVIDENCE_TEXT:
            case R2_EVIDENCE_BLOB:
                if (!f->bytes) return 0;
                break;
            default: return 0;
        }
    }
    return 1;
}

/* 1 exact same snapshot of the same scoped record, 0 different, -1 invalid.
 * No hash collisions or timestamp-only revision tests. This is a comparison
 * of selected adapter fields, not of arbitrary omitted source columns. */
static inline int r2_evidence_snapshot_equal(const R2EvidenceKey *a_key,
    const R2EvidenceRecord *a, const R2EvidenceKey *b_key,
    const R2EvidenceRecord *b)
{
    if (!r2_evidence_key_valid(a_key) || !r2_evidence_key_valid(b_key) ||
        !r2_evidence_record_valid(a) || !r2_evidence_record_valid(b) ||
        a_key->owner != a->owner || a_key->id != a->id ||
        b_key->owner != b->owner || b_key->id != b->id) return -1;
    if (!r2_evidence_key_equal(a_key, b_key)) return 0;
    for (size_t i = 0; i < a->field_count; ++i) {
        const R2EvidenceField *x = &a->fields[i], *y = &b->fields[i];
        if (x->type != y->type) return 0;
        switch (x->type) {
            case R2_EVIDENCE_INTEGER:
                if (x->integer != y->integer) return 0;
                break;
            case R2_EVIDENCE_REAL:
                if (memcmp(&x->real, &y->real, sizeof(x->real))) return 0;
                break;
            case R2_EVIDENCE_TEXT:
            case R2_EVIDENCE_BLOB:
                if (x->length != y->length ||
                    memcmp(x->bytes, y->bytes, x->length)) return 0;
                break;
            case R2_EVIDENCE_NULL: break;
            default: return -1;
        }
    }
    return 1;
}

static inline int r2_evidence_ref_add(R2EvidenceNativeRefs *out,
    R2EvidenceOwner owner, int64_t id, R2EvidenceRefRole role)
{
    if (id <= 0 || out->count >= sizeof(out->refs)/sizeof(out->refs[0]))
        return -1;
    out->refs[out->count++] = (R2EvidenceNativeRef){owner,id,role};
    return 0;
}

static inline int r2_evidence_ref_field(R2EvidenceNativeRefs *out,
    const R2EvidenceField *f, R2EvidenceOwner owner, R2EvidenceRefRole role,
    int optional, int legacy_zero)
{
    if (optional && f->type == R2_EVIDENCE_NULL) return 0;
    if (f->type != R2_EVIDENCE_INTEGER) return -1;
    if (optional && legacy_zero && f->integer == 0) return 0;
    return r2_evidence_ref_add(out, owner, f->integer, role);
}

/* Extract native targets without guessing their database generation.
 * Caller must resolve each target in the correct owner and generation.
 * Even when both targets resolve, an edge is not an independent event.
 * A diary/visual link is not automatically a same-observation assertion.
 * Invalid link fields fail without returning a misleading partial set. */
static inline int r2_evidence_native_refs(const R2EvidenceRecord *r,
                                          R2EvidenceNativeRefs *out)
{
    if (!out) return -1;
    *out = (R2EvidenceNativeRefs){0};
    if (!r2_evidence_record_valid(r)) return -1;
    R2EvidenceNativeRefs result = {0};
    switch (r->owner) {
        case R2_EVIDENCE_MEMORY: break;
        case R2_EVIDENCE_LIFE_LOG:
            if (r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_LOG_RELATED],
                R2_EVIDENCE_LIFE_LOG,R2_EVIDENCE_REF_RELATED_EVENT,1,0)) return -1;
            break;
        case R2_EVIDENCE_DIARY:
            if (r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_DIARY_LOG_ID],
                R2_EVIDENCE_LIFE_LOG,R2_EVIDENCE_REF_DIARY_LOG,1,1)) return -1;
            break;
        case R2_EVIDENCE_VISUAL:
            if (r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_VISUAL_LOG_ID],
                R2_EVIDENCE_LIFE_LOG,R2_EVIDENCE_REF_VISUAL_LOG,1,0)) return -1;
            break;
        case R2_EVIDENCE_SENSORY_INDEX:
            if (r2_evidence_ref_add(&result,R2_EVIDENCE_LIFE_LOG,r->id,
                    R2_EVIDENCE_REF_INDEXED_EVENT) ||
                r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_SENSORY_DIARY_ID],
                    R2_EVIDENCE_DIARY,R2_EVIDENCE_REF_INDEX_DIARY,1,0) ||
                r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_SENSORY_REFLECTION_DIARY_ID],
                    R2_EVIDENCE_DIARY,R2_EVIDENCE_REF_REFLECTION_DIARY,1,0)) return -1;
            break;
        case R2_EVIDENCE_LIFE_LINK:
            if (r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_LINK_FROM],
                    R2_EVIDENCE_LIFE_LOG,R2_EVIDENCE_REF_EDGE_FROM,0,0) ||
                r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_LINK_TO],
                    R2_EVIDENCE_LIFE_LOG,R2_EVIDENCE_REF_EDGE_TO,0,0)) return -1;
            break;
        case R2_EVIDENCE_ACTIVITY:
            if (r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_ACTIVITY_START_ID],
                    R2_EVIDENCE_LIFE_LOG,R2_EVIDENCE_REF_ACTIVITY_START,0,0) ||
                r2_evidence_ref_field(&result,&r->fields[R2_EVIDENCE_ACTIVITY_END_ID],
                    R2_EVIDENCE_LIFE_LOG,R2_EVIDENCE_REF_ACTIVITY_END,1,0)) return -1;
            break;
        default: return -1;
    }
    *out = result;
    return 0;
}

/* Generation and rows were captured from one committed source snapshot.
 * Return codes: 0 success (including empty page), 1 unenrolled source,
 * -1 unavailable or invalid. The opt-in Life Log reader can report an
 * identified over-budget row with an empty page and -2. */
typedef struct {
    R2EvidenceGeneration generation;
    R2EvidencePage page;
    /* Set only by the opt-in Life Log budget report. It owns no payload. */
    R2EvidencePayloadLimit oversized;
} R2EvidenceScopedPage;

static inline void r2_evidence_scoped_release(R2EvidenceScopedPage *p)
{
    if (!p) return;
    r2_evidence_release(&p->page);
    *p = (R2EvidenceScopedPage){0};
}

/* Explicit owner enrollment is additive and is never called from startup
 * or from the existing foreground retrieval path in this implementation. */
int r2_memory_evidence_enroll(R2EvidenceGeneration *out);
int r2_log_evidence_enroll(R2EvidenceGeneration *out);
int r2_diary_evidence_enroll(R2EvidenceGeneration *out);
int r2_visual_evidence_enroll(R2EvidenceGeneration *out);
int r2_sj_evidence_enroll(R2EvidenceGeneration *out);

int r2_memory_evidence_scoped_page(int64_t after, int64_t through,
                                  size_t limit, R2EvidenceScopedPage *out);
int r2_log_evidence_scoped_page(int64_t after, int64_t through,
                               size_t limit, R2EvidenceScopedPage *out);
/* The historical scanner can inspect a committed row identity when its
 * payload exceeds the adapter's per-page allocation limit. */
int r2_log_evidence_scoped_page_with_limit(int64_t after, int64_t through,
                                          size_t limit, R2EvidenceScopedPage *out);
/* Conversation discovery only: same exact payload, filtered native type,
 * same generation snapshot and oversized/incomplete turn reporting. */
int r2_log_turn_discovery_page(int64_t after,int64_t through,
                               size_t limit,R2EvidenceScopedPage *out);
int r2_diary_evidence_scoped_page(int64_t after, int64_t through,
                                 size_t limit, R2EvidenceScopedPage *out);
int r2_visual_evidence_scoped_page(int64_t after, int64_t through,
                                  size_t limit, R2EvidenceScopedPage *out);
int r2_sj_evidence_scoped_page(int64_t after, int64_t through,
                              size_t limit, R2EvidenceScopedPage *out);
int r2_log_link_evidence_scoped_page(int64_t after, int64_t through,
                                    size_t limit, R2EvidenceScopedPage *out);
int r2_log_activity_evidence_scoped_page(int64_t after, int64_t through,
                                        size_t limit, R2EvidenceScopedPage *out);

/* Session and both boundary events from a single Life Log read transaction.
 * Missing rows remain empty pages; malformed native references are explicit.
 * The returned open/ended state is historical owner state, not live hardware. */
typedef struct {
    R2EvidenceScopedPage session, start, end;
    int refs_valid, has_end;
} R2EvidenceActivityBundle;

static inline void r2_evidence_activity_bundle_release(R2EvidenceActivityBundle *b)
{
    if (!b) return;
    r2_evidence_scoped_release(&b->session);
    r2_evidence_scoped_release(&b->start);
    r2_evidence_scoped_release(&b->end);
    *b=(R2EvidenceActivityBundle){0};
}

/* 0 committed snapshot (possibly missing session), 1 unenrolled, -1 error. */
int r2_log_activity_evidence_bundle(int64_t session_id,R2EvidenceActivityBundle *out);
/* A bounded next-session bundle, including its original event boundaries.
 * session.page retains its keyset cursor and one-row lookahead. */
int r2_log_activity_evidence_next(int64_t after,int64_t through,R2EvidenceActivityBundle *out);

typedef struct {
    R2EvidenceGeneration generation;
    R2EvidenceOwner owner;
    int64_t through, excluded_nonpositive;
} R2EvidenceBounds;

/* Generation and high-water ID from the same source snapshot. Positive IDs
 * are the supported scan range; report excluded legacy IDs separately. */
int r2_log_evidence_bounds(R2EvidenceOwner owner,R2EvidenceBounds *out);

/* Original directed edge and both endpoints in one Life Log snapshot. */
typedef struct {
    R2EvidenceScopedPage edge, from, to;
    int refs_valid;
} R2EvidenceRelationBundle;

static inline void r2_evidence_relation_bundle_release(R2EvidenceRelationBundle *b)
{
    if (!b) return;
    r2_evidence_scoped_release(&b->edge);
    r2_evidence_scoped_release(&b->from);
    r2_evidence_scoped_release(&b->to);
    *b=(R2EvidenceRelationBundle){0};
}

int r2_log_relation_evidence_bundle(int64_t edge_id,R2EvidenceRelationBundle *out);
int r2_log_relation_evidence_next(int64_t after,int64_t through,R2EvidenceRelationBundle *out);

#endif
