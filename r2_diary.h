#ifndef R2_DIARY_H
#define R2_DIARY_H

#include <stddef.h>
#include <stdint.h>

/*
 * ============================================================
 * R2 FILESYSTEM LAYOUT
 * ============================================================
 *
 * /home/x/R2_Home/
 *
 * ├── R2/
 * │   ├── r2.c
 * │   ├── r2_diary.c
 * │   ├── r2_diary.h
 * │   ├── r2_memory.db
 * │   └── r2_original_conversation.txt
 * │
 * └── R2_Diary/
 *     └── YYYY-MM-DD.md
 *
 * R2_ROOT      = entire R2 workspace
 * R2_HOME      = R2's kernel/code directory
 * R2_WORKSPACE = root exposed to R2's filesystem tools
 * R2_DIARY_DIR = private diary directory
 *
 * ============================================================
 */

#ifndef R2_ROOT
#define R2_ROOT "/home/x/R2_Home"
#endif
#ifndef R2_HOME
#define R2_HOME R2_ROOT "/R2"
#endif
#ifndef R2_WORKSPACE
#define R2_WORKSPACE R2_ROOT
#endif

#ifndef R2_DIARY_DATABASE
#define R2_DIARY_DATABASE R2_HOME "/r2_memory.db"
#endif
#ifndef R2_DIARY_DIR
#define R2_DIARY_DIR R2_ROOT "/R2_Diary"
#endif


/* ============================================================
   DIARY LIFECYCLE
   ============================================================ */

int r2_diary_init(void);

void r2_diary_shutdown(void);

/* Reconcile all existing/pending diary entries with Life Log and memory.
 * Uses bounded pages rather than stopping at the first legacy batch; returns
 * linked-entry count, or -1 on a query/allocation error or if all attempts fail. */
int r2_diary_reconnect_history(int limit);


/* ============================================================
   DIARY OPERATIONS
   ============================================================ */

int r2_diary_write(
    const char *entry
);
/* Stable ID of the actual inserted row, protected by the diary write lock. */
int r2_diary_write_with_id(const char *entry, int64_t *entry_id_out);

/* Commit reflection prose, speech IDs and the pending Markdown record.
   Publish the mirror separately after releasing conversation ownership. */
int r2_diary_stage_reflection(const char *entry, const int64_t *speech_ids,
                              size_t speech_count, int64_t *entry_id_out);

/* The optional two review IDs refer to initial and post-action evidence. */
int r2_diary_stage_reviewed_reflection(const char *entry, const int64_t *speech_ids,
                                       size_t speech_count, const int64_t reviews[2],
                                       int64_t *entry_id_out);
int r2_diary_stage_reflection_with_tool(const char *entry, const int64_t *speech_ids,
                                       size_t speech_count, const int64_t reviews[2],
                                       const char *tool_result, int64_t *entry_id_out);

/* Retry pending Markdown appends in order within each day. */
int r2_diary_replay_mirrors(void);

/* Scheduler-only bounded recovery. 1 means continuation or yield, 0
 * ends the captured pass, and -1 leaves the failing work pending. */
enum { R2_DIARY_REPAIR_HISTORY = 1, R2_DIARY_REPAIR_MIRRORS = 2 };
int r2_diary_repair_step(int lane, int limit, int (*yield)(void));

char *r2_diary_recent(
    int count
);

char *r2_diary_search(
    const char *query,
    int limit
);

/* Visit complete rows by SQLite ID. Row text is borrowed for the callback.
 * Return nonzero from the callback to stop. A result of 1 reports malformed
 * rows were omitted, while -1 means discard the partial results.
 * Callbacks must not reenter the provider. */
int r2_diary_visit_search(const char *query, int limit,
    int (*visit)(void *context, int64_t id, const char *row, size_t length),
    void *context);


/* ============================================================
   REFLECTION
   ============================================================ */

char *r2_diary_build_reflection_context(
    int limit
);


/* ============================================================
   WORKSPACE
   ============================================================ */

char *r2_workspace_list(
    const char *relative
);

char *r2_workspace_read(
    const char *relative,
    size_t *size
);

char *r2_workspace_read_chunk(
    const char *relative,
    long offset,
    size_t length,
    size_t *out_size,
    long *next_offset
);

char *r2_workspace_search(
    const char *relative,
    const char *query
);


/* ============================================================
   TOOL INTERFACE
   ============================================================ */

char *r2_diary_tool(
    const char *request,
    const char *reply
);


#endif /* R2_DIARY_H */
