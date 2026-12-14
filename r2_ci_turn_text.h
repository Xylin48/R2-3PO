#ifndef R2_CI_TURN_TEXT_H
#define R2_CI_TURN_TEXT_H
#include "r2_ci_episode_sqlite.h"

static inline const R2EvidenceField *r2_ci_reasoning_user(const R2EvidenceRecord *r)
{
    if(!r2_ci_turn_valid(r)) return NULL;
    const R2EvidenceField *f=&r->fields[R2_EVIDENCE_LOG_ARCHIVE_USER];
    if(f->type==R2_EVIDENCE_NULL) f=&r->fields[R2_EVIDENCE_LOG_PENDING_USER];
    return f->type==R2_EVIDENCE_TEXT && f->bytes && f->length && !memchr(f->bytes,0,f->length)?f:NULL;
}
#endif
