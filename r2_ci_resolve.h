#ifndef R2_CI_RESOLVE_H
#define R2_CI_RESOLVE_H

#include "r2_ci_episode_sqlite.h"

typedef enum {
    R2_CI_NOT_REQUESTED = 0,
    R2_CI_RESOLVED,
    R2_CI_MISSING,
    R2_CI_UNENROLLED,
    R2_CI_GENERATION_CHANGED,
    R2_CI_UNAVAILABLE,
    R2_CI_INVALID
} R2CIResolution;

/* Reader must implement the scoped-page contract. Returned page is owned
 * by the caller. An over-budget Life Log result can carry native identity
 * for the scanner, while ordinary lookups treat it as unavailable. */
typedef int (*R2CISourceReader)(void *context,R2EvidenceOwner owner,
    int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out);

/* Production dispatch uses the existing owners, never a second writer. */
static inline int r2_ci_owner_reader(void *context,R2EvidenceOwner owner,
    int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    (void)context;
    switch (owner) {
        case R2_EVIDENCE_MEMORY: return r2_memory_evidence_scoped_page(after,through,limit,out);
        case R2_EVIDENCE_LIFE_LOG: return r2_log_evidence_scoped_page_with_limit(after,through,limit,out);
        case R2_EVIDENCE_DIARY: return r2_diary_evidence_scoped_page(after,through,limit,out);
        case R2_EVIDENCE_VISUAL: return r2_visual_evidence_scoped_page(after,through,limit,out);
        case R2_EVIDENCE_SENSORY_INDEX: return r2_sj_evidence_scoped_page(after,through,limit,out);
        case R2_EVIDENCE_LIFE_LINK: return r2_log_link_evidence_scoped_page(after,through,limit,out);
        case R2_EVIDENCE_ACTIVITY: return r2_log_activity_evidence_scoped_page(after,through,limit,out);
        default: if (out) *out=(R2EvidenceScopedPage){0}; return -1;
    }
}

/* Read exactly the requested identity. Failure states return no source
 * payload. A missing ID is meaningful only within the matching generation. */
static inline R2CIResolution r2_ci_resolve_key(R2CISourceReader read,void *context,
    const R2EvidenceKey *key,R2EvidenceScopedPage *out)
{
    if (!out) return R2_CI_INVALID;
    *out=(R2EvidenceScopedPage){0};
    if (!read || !r2_evidence_key_valid(key)) return R2_CI_INVALID;
    int rc=read(context,key->owner,key->id-1,key->id,1,out);
    R2CIResolution result=R2_CI_INVALID;
    if (rc==1) result=R2_CI_UNENROLLED;
    else if (rc!=0) result=R2_CI_UNAVAILABLE;
    else if (!r2_evidence_generation_valid(&out->generation)) result=R2_CI_INVALID;
    else if (memcmp(out->generation.bytes,key->generation.bytes,R2_EVIDENCE_GENERATION_BYTES)) result=R2_CI_GENERATION_CHANGED;
    else if (out->page.has_more) result=R2_CI_INVALID;
    else if (!out->page.count && out->page.next_after_id==key->id-1) result=R2_CI_MISSING;
    else if (out->page.count==1 && out->page.records && out->page.next_after_id==key->id &&
        r2_evidence_record_valid(out->page.records) && out->page.records->owner==key->owner &&
        out->page.records->id==key->id) return R2_CI_RESOLVED;
    r2_evidence_scoped_release(out);
    return result;
}

typedef struct {
    R2CITurnEpisode episode;
    R2CIResolution anchor_status,sensory_status;
    R2EvidenceScopedPage anchor,sensory;
} R2CIResolvedTurn;

static inline void r2_ci_resolved_turn_release(R2CIResolvedTurn *out)
{
    if (!out) return;
    r2_evidence_scoped_release(&out->anchor);
    r2_evidence_scoped_release(&out->sensory);
    *out=(R2CIResolvedTurn){0};
}

/* 1 index entry found (inspect both resolution statuses), 0 no entry,
 * -1 index error. Never hand out member evidence when its anchor is absent,
 * changed generation or invalid. Separate source snapshots do not establish
 * a globally atomic view. Do not persist these returned text fields. */
static inline int r2_ci_resolve_turn(sqlite3 *index,int64_t id,
    R2CISourceReader read,void *context,R2CIResolvedTurn *out)
{
    if (!out) return -1;
    *out=(R2CIResolvedTurn){0};
    if (!read) return -1;
    int rc=r2_ci_read_turn(index,id,&out->episode);
    if (rc!=1) return rc;
    out->anchor_status=r2_ci_resolve_key(read,context,&out->episode.anchor,&out->anchor);
    if (out->anchor_status==R2_CI_RESOLVED && !r2_ci_turn_valid(out->anchor.page.records)) {
        r2_evidence_scoped_release(&out->anchor);
        out->anchor_status=R2_CI_INVALID;
    }
    if (out->anchor_status!=R2_CI_RESOLVED || !out->episode.has_sensory) return 1;
    out->sensory_status=r2_ci_resolve_key(read,context,&out->episode.sensory,&out->sensory);
    if (out->sensory_status==R2_CI_RESOLVED && !r2_ci_field_text(
        &out->sensory.page.records->fields[R2_EVIDENCE_SENSORY_KIND],"conversation")) {
        r2_evidence_scoped_release(&out->sensory);
        out->sensory_status=R2_CI_INVALID;
    }
    return 1;
}

#endif
