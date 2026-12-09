#ifndef R2_EVIDENCE_H
#define R2_EVIDENCE_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* Cognitive integration Phase A: read-only snapshots of existing owners.
 * IDs are scoped by owner, and by the current opened database set.
 * Persistent store-generation identity is a later contract, not inferred
 * from a filename or from equality of record contents. */
typedef enum {
    R2_EVIDENCE_MEMORY = 1,
    R2_EVIDENCE_LIFE_LOG = 2
} R2EvidenceOwner;

typedef enum {
    R2_EVIDENCE_NULL = 0,
    R2_EVIDENCE_INTEGER,
    R2_EVIDENCE_REAL,
    R2_EVIDENCE_TEXT,
    R2_EVIDENCE_BLOB
} R2EvidenceType;

typedef struct {
    R2EvidenceType type;
    int64_t integer;
    double real;
    unsigned char *bytes;
    size_t length;
} R2EvidenceField;

/* Field order is a versioned interface, independent of physical table order. */
enum {
    R2_EVIDENCE_MEMORY_TEXT, R2_EVIDENCE_MEMORY_CATEGORY,
    R2_EVIDENCE_MEMORY_CREATED, R2_EVIDENCE_MEMORY_UPDATED,
    R2_EVIDENCE_MEMORY_FIELDS
};
enum {
    R2_EVIDENCE_LOG_UTC, R2_EVIDENCE_LOG_LOCAL, R2_EVIDENCE_LOG_MONOTONIC,
    R2_EVIDENCE_LOG_SESSION, R2_EVIDENCE_LOG_CATEGORY, R2_EVIDENCE_LOG_TYPE,
    R2_EVIDENCE_LOG_SUMMARY, R2_EVIDENCE_LOG_DETAILS, R2_EVIDENCE_LOG_SOURCE,
    R2_EVIDENCE_LOG_RELATED, R2_EVIDENCE_LOG_MEMORY_SAVED,
    R2_EVIDENCE_LOG_ARCHIVE_ID, R2_EVIDENCE_LOG_ARCHIVE_USER,
    R2_EVIDENCE_LOG_ARCHIVE_REPLY, R2_EVIDENCE_LOG_PENDING_USER,
    R2_EVIDENCE_LOG_PENDING_REPLY, R2_EVIDENCE_LOG_FIELDS
};

#define R2_EVIDENCE_MAX_FIELDS R2_EVIDENCE_LOG_FIELDS
#define R2_EVIDENCE_MAX_PAGE 64

typedef struct {
    R2EvidenceOwner owner;
    int64_t id;
    size_t field_count;
    R2EvidenceField fields[R2_EVIDENCE_MAX_FIELDS];
} R2EvidenceRecord;

typedef struct {
    R2EvidenceRecord *records;
    size_t count;
    int64_t next_after_id;
    int has_more;
} R2EvidencePage;

static inline void r2_evidence_release(R2EvidencePage *page)
{
    if (!page) return;
    for (size_t i = 0; i < page->count; ++i)
        for (size_t j = 0; j < page->records[i].field_count; ++j)
            free(page->records[i].fields[j].bytes);
    free(page->records);
    *page = (R2EvidencePage){0};
}

/* Read committed rows in (after_id, through_id], ascending, with a
 * one-row lookahead. through_id is an explicit caller-supplied bound;
 * INT64_MAX selects the currently available range. Empty is success.
 * The caller supplies a fresh/cleared page and releases it after use.
 * A failure leaves an empty page; no partial snapshot is returned.
 * Each page is a statement snapshot, not a multi-page transaction.
 * Revisions and deletions require later reconciliation, not just cursors.
 * Read while the respective owner is initialized; no side effects.
 * Exact lookup: success with zero rows means the native ID is absent. */
int r2_memory_evidence_page(int64_t after_id, int64_t through_id,
                            size_t limit, R2EvidencePage *page);
int r2_log_evidence_page(int64_t after_id, int64_t through_id,
                         size_t limit, R2EvidencePage *page);
int r2_memory_evidence_get(int64_t id, R2EvidencePage *page);
int r2_log_evidence_get(int64_t id, R2EvidencePage *page);

#endif
