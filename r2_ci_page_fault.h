#ifndef R2_CI_PAGE_FAULT_H
#define R2_CI_PAGE_FAULT_H
#include <stddef.h>
#include <stdint.h>

/* A discovery error may have an exact selected record identity. This is
 * visit metadata, never a successful page or a completed evidence read.
 * before counts earlier selected records withheld with the failed page.
 * A zero id means no record-local failure could be identified. */
typedef struct {
    int64_t id;
    size_t before;
} R2CIPageFault;
#endif
