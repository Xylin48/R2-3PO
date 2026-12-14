#ifndef R2_CI_REASONING_BASIS_H
#define R2_CI_REASONING_BASIS_H
#include "r2_ci_registry.h"
#define R2_CI_REASON_INPUT_MAX 3

/* 1 current observed basis, 0 known changed, 2 currently unavailable,
 * -1 invalid snapshot. A later refresh of identical bytes is fine, but
 * an older observation cannot stand in for the actual fresh receipt.
 * No owner callback runs inside this transaction. */
static inline int r2_ci_reasoning_basis_current_tx(sqlite3 *index,const R2CIRevision *fresh,size_t count)
{
    if(!index || sqlite3_get_autocommit(index) || !fresh || !count || count>R2_CI_REASON_INPUT_MAX) return -1;
    for(size_t i=0;i<count;i++)
        if(!r2_evidence_key_valid(&fresh[i].key) || fresh[i].key.owner!=R2_EVIDENCE_LIFE_LOG ||
            fresh[i].status!=R2_CI_RESOLVED || fresh[i].known!=R2_CI_REV_PRESENT ||
            fresh[i].revision<=0 || fresh[i].observation<fresh[i].revision) return -1;
    R2CIRegistryOwner owner={0};
    int n=r2_ci_registry_read_tx(index,R2_EVIDENCE_LIFE_LOG,&owner);
    if(n<0) return -1;
    if(!n || owner.status!=R2_CI_RESOLVED) return 2;
    int unavailable=0;
    for(size_t i=0;i<count;i++) {
        if(memcmp(owner.last_generation.bytes,fresh[i].key.generation.bytes,16)) return 0;
        R2CIRevision current={0};
        n=r2_ci_revision_read_tx(index,&fresh[i].key,&current);
        if(n!=1 || current.observation<fresh[i].observation) return -1;
        if(current.status==R2_CI_MISSING || current.status==R2_CI_GENERATION_CHANGED) return 0;
        if(current.status!=R2_CI_RESOLVED) {unavailable=1;continue;}
        if(!r2_ci_revision_matches(&fresh[i],&current)) return 0;
    }
    return unavailable?2:1;
}
#endif
