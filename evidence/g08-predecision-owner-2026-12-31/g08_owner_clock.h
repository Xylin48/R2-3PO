#ifndef G08_OWNER_CLOCK_H
#define G08_OWNER_CLOCK_H
#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    const char *name;
    int level, semantic, resume_only;
    int64_t receipt;
    uint64_t wall, cpu, child_wall, child_cpu;
} G08Scope;

typedef struct {
    const char *name;
    unsigned level;
    int semantic, resume_only;
    int64_t receipt;
    uint64_t start, wall, cpu, children_wall, children_cpu;
} G08Row;

static _Thread_local G08Scope *g08_top[32];
static _Thread_local unsigned g08_depth, g08_count;
static _Thread_local G08Row g08_rows[256];

static inline uint64_t g08_clock(clockid_t clock)
{
    struct timespec now;
    if (clock_gettime(clock, &now)) abort();
    return (uint64_t)now.tv_sec * 1000000000U + (uint64_t)now.tv_nsec;
}

static inline void g08_start(G08Scope *scope, const char *name, int root)
{
    *scope = (G08Scope){.level = -1, .semantic = -99};
    if (!root && !g08_depth) return;
    if (g08_depth >= sizeof(g08_top) / sizeof(*g08_top)) abort();
    scope->name = name;
    scope->level = (int)g08_depth;
    g08_top[g08_depth++] = scope;
    scope->wall = g08_clock(CLOCK_MONOTONIC);
    scope->cpu = g08_clock(CLOCK_THREAD_CPUTIME_ID);
}

static inline void g08_stop(G08Scope *scope)
{
    if (scope->level < 0) return;
    uint64_t cpu = g08_clock(CLOCK_THREAD_CPUTIME_ID) - scope->cpu;
    uint64_t wall = g08_clock(CLOCK_MONOTONIC) - scope->wall;
    if (!g08_depth || g08_top[--g08_depth] != scope ||
        g08_count >= sizeof(g08_rows) / sizeof(*g08_rows)) abort();
    g08_rows[g08_count++] = (G08Row){scope->name, g08_depth, scope->semantic, scope->resume_only,
        scope->receipt, scope->wall, wall, cpu, scope->child_wall, scope->child_cpu};
    if (g08_depth) {
        G08Scope *parent = g08_top[g08_depth - 1];
        parent->child_wall += wall;
        parent->child_cpu += cpu;
        return;
    }
    for (unsigned i = 0; i < g08_count; i++) {
        G08Row *r = &g08_rows[i];
        fprintf(stderr, "G08_OWNER %s %u %d %d %lld %llu %llu %llu %llu %llu\n",
                r->name, r->level, r->semantic, r->resume_only, (long long)r->receipt,
                (unsigned long long)r->start, (unsigned long long)r->wall,
                (unsigned long long)r->cpu, (unsigned long long)r->children_wall,
                (unsigned long long)r->children_cpu);
    }
    g08_count = 0;
}

#define G08_SCOPE(root) \
    G08Scope g08_trace __attribute__((cleanup(g08_stop))); \
    g08_start(&g08_trace, __func__, (root))

static inline int g08_sql(sqlite3 *db, const char *sql, const char *phase)
{
    G08Scope scope __attribute__((cleanup(g08_stop)));
    g08_start(&scope, phase, 0);
    int rc = sqlite3_exec(db, sql, NULL, NULL, NULL);
    scope.semantic = rc;
    return rc;
}
#endif
