#include "Log.h"
#include "r2_diary.h"

#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The Life Log is exercised without external sensors or an Ollama server. */
void r2_sj_index_event(int64_t event_id, const char *category,
                       const char *event_type, const char *source)
{
    (void)event_id;
    (void)category;
    (void)event_type;
    (void)source;
}

static void require_query(sqlite3 *db, const char *sql, int64_t id,
                          const char *first, const char *second, int64_t expected)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, id);
    if (rc == SQLITE_OK && first)
        rc = sqlite3_bind_text(st, 2, first, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK && second)
        rc = sqlite3_bind_text(st, 3, second, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc != SQLITE_ROW || sqlite3_column_int64(st, 0) != expected) {
        fprintf(stderr, "FAIL: query result mismatch for event %lld (rc=%d)\n",
                (long long)id, rc);
        sqlite3_finalize(st);
        exit(1);
    }
    sqlite3_finalize(st);
}

static void sql(sqlite3 *db, const char *statement)
{
    char *error = NULL;
    if (sqlite3_exec(db, statement, NULL, NULL, &error) != SQLITE_OK) {
        fprintf(stderr, "FAIL: %s\n", error ? error : sqlite3_errmsg(db));
        sqlite3_free(error);
        exit(1);
    }
}

static void require_conversation_count(int64_t expected)
{
    char line[96];
    snprintf(line, sizeof(line), "Conversation turns: %lld\n", (long long)expected);
    char *report = r2_log_status_report();
    if (!report || !strstr(report, line)) {
        fprintf(stderr, "FAIL: Life Log status should contain %s", line);
        free(report);
        exit(1);
    }
    free(report);
}

static void require_latest_conversation(int64_t expected_id, const char *user, const char *reply)
{
    char *actual_user = NULL, *actual_reply = NULL;
    int64_t id = r2_log_latest_conversation(&actual_user, &actual_reply);
    int user_matches = user ? actual_user && strcmp(user, actual_user) == 0 : !actual_user;
    int reply_matches = reply ? actual_reply && strcmp(reply, actual_reply) == 0 : !actual_reply;
    free(actual_user);
    free(actual_reply);
    if (id != expected_id || !user_matches || !reply_matches) {
        fputs("FAIL: the latest committed dialogue or its provenance differed.\n", stderr);
        exit(1);
    }
}

static int yield_replay_fixture(void) { return 1; }

int main(void)
{
    const char *user = "USER_EXACT_PENDING_TURN_é_73628";
    const char *reply = "ASSISTANT_EXACT_PENDING_REPLY_🐈_52817";
    if (r2_log_init() != 0) {
        fputs("FAIL: could not initialize Life Log\n", stderr);
        return 1;
    }
    sqlite3 *db = NULL;
    if (sqlite3_open(R2_DIARY_DATABASE, &db) != SQLITE_OK) {
        fputs("FAIL: could not connect to fixture SQLite store\n", stderr);
        return 1;
    }
    sqlite3_stmt *count = NULL;
    if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM (SELECT event_id FROM "
            "r2_log_conversations UNION SELECT event_id FROM "
            "r2_log_pending_conversations);", -1, &count, NULL) != SQLITE_OK ||
        sqlite3_step(count) != SQLITE_ROW) {
        sqlite3_finalize(count);
        return 1;
    }
    int64_t initial_count = sqlite3_column_int64(count, 0);
    sqlite3_finalize(count);
    require_conversation_count(initial_count);
    sql(db, "CREATE TRIGGER block_archive BEFORE INSERT ON r2_log_conversations "
            "BEGIN SELECT RAISE(ABORT, 'injected archive write failure'); END;");
    int64_t event_id = r2_log_conversation_turn(user, reply);
    if (event_id <= 0) {
        fputs("FAIL: accepted conversation turn disappeared after archive failure\n", stderr);
        return 1;
    }
    require_query(db, "SELECT count(*) FROM r2_log_events "
                     "WHERE id=?1 AND event_type='conversation_turn'", event_id, NULL, NULL, 1);
    require_query(db, "SELECT count(*) FROM r2_log_pending_conversations "
                     "WHERE event_id=?1 AND user_text=?2 AND assistant_text=?3",
                  event_id, user, reply, 1);
    require_query(db, "SELECT count(*) FROM r2_log_conversations WHERE event_id=?1",
                  event_id, NULL, NULL, 0);
    require_latest_conversation(event_id, user, reply);
    require_conversation_count(initial_count + 1);

    if (r2_log_replay_conversation_archives() != -1) {
        fputs("FAIL: live replay reported success while archive writes remained blocked.\n", stderr);
        return 1;
    }
    sql(db, "DROP TRIGGER block_archive;");
    /* A queued copy which no longer agrees with the accepted event must
       survive for diagnosis and must never become searchable dialogue. */
    sql(db, "UPDATE r2_log_pending_conversations SET assistant_text='WRONG_REPLAY_FIXTURE' "
            "WHERE event_id=(SELECT MAX(event_id) FROM r2_log_pending_conversations);");
    if (r2_log_replay_conversation_archives() != -1) {
        fputs("FAIL: replay accepted dialogue that disagreed with the committed event.\n", stderr);
        return 1;
    }
    require_latest_conversation(-1, NULL, NULL);
    require_query(db, "SELECT count(*) FROM r2_log_pending_conversations "
                      "WHERE event_id=?1 AND assistant_text='WRONG_REPLAY_FIXTURE'",
                  event_id, NULL, NULL, 1);
    require_query(db, "SELECT count(*) FROM r2_log_conversations WHERE event_id=?1",
                  event_id, NULL, NULL, 0);
    sql(db, "UPDATE r2_log_pending_conversations SET assistant_text='ASSISTANT_EXACT_PENDING_REPLY_🐈_52817' "
            "WHERE event_id=(SELECT MAX(event_id) FROM r2_log_pending_conversations);");
    const char *archive_ack_mutations[] = {
        "CREATE TRIGGER mutate_archive_ack AFTER DELETE ON r2_log_pending_conversations "
        "BEGIN INSERT INTO r2_log_pending_conversations(event_id,user_text,assistant_text) "
        "VALUES(OLD.event_id,OLD.user_text,OLD.assistant_text); END;",
        "CREATE TRIGGER mutate_archive_ack AFTER DELETE ON r2_log_pending_conversations "
        "BEGIN UPDATE r2_log_conversations SET assistant_text='wrong' WHERE event_id=OLD.event_id; END;"
    };
    for (size_t i = 0; i < sizeof(archive_ack_mutations) / sizeof(archive_ack_mutations[0]); ++i) {
        sql(db, archive_ack_mutations[i]);
        if (r2_log_replay_conversation_archives() != -1) {
            fputs("FAIL: inconsistent archive acknowledgement reported success.\n", stderr);
            return 1;
        }
        require_query(db, "SELECT count(*) FROM r2_log_pending_conversations "
                          "WHERE event_id=?1 AND user_text=?2 AND assistant_text=?3",
                      event_id, user, reply, 1);
        require_query(db, "SELECT count(*) FROM r2_log_conversations WHERE event_id=?1",
                      event_id, NULL, NULL, 0);
        sql(db, "DROP TRIGGER mutate_archive_ack;");
    }
    if (r2_log_replay_conversation_archives() != 0 ||
        r2_log_replay_conversation_archives() != 0) {
        fputs("FAIL: live replay did not repair the archive exactly once.\n", stderr);
        return 1;
    }
    require_query(db, "SELECT count(*) FROM r2_log_conversations "
                     "WHERE event_id=?1 AND user_text=?2 AND assistant_text=?3",
                  event_id, user, reply, 1);
    require_query(db, "SELECT count(*) FROM r2_log_pending_conversations WHERE event_id=?1",
                  event_id, NULL, NULL, 0);
    require_conversation_count(initial_count + 1);

    /* Exercise startup recovery separately with another accepted turn. */
    sql(db, "CREATE TRIGGER block_archive BEFORE INSERT ON r2_log_conversations "
            "BEGIN SELECT RAISE(ABORT, 'injected archive write failure'); END;");
    int64_t pending_after_reopen = r2_log_conversation_turn(user, reply);
    if (pending_after_reopen <= event_id) {
        fputs("FAIL: second accepted turn did not receive a new event ID.\n", stderr);
        return 1;
    }
    require_query(db, "SELECT count(*) FROM r2_log_pending_conversations WHERE event_id=?1",
                  pending_after_reopen, NULL, NULL, 1);
    require_conversation_count(initial_count + 2);
    sql(db, "DROP TRIGGER block_archive;");
    sqlite3_close(db);
    r2_log_shutdown();
    if (r2_log_init() != 0) {
        fputs("FAIL: restart did not reopen the durable Life Log\n", stderr);
        return 1;
    }
    if (sqlite3_open(R2_DIARY_DATABASE, &db) != SQLITE_OK) {
        fputs("FAIL: could not reopen fixture SQLite store\n", stderr);
        return 1;
    }
    require_query(db, "SELECT count(*) FROM r2_log_conversations "
                     "WHERE event_id=?1 AND user_text=?2 AND assistant_text=?3",
                  event_id, user, reply, 1);
    require_query(db, "SELECT count(*) FROM r2_log_pending_conversations WHERE event_id=?1",
                  event_id, NULL, NULL, 0);
    require_query(db, "SELECT count(*) FROM r2_log_events WHERE id=?1 "
                     "AND event_type='conversation_turn'", event_id, NULL, NULL, 1);
    require_query(db, "SELECT count(*) FROM r2_log_conversations "
                     "WHERE event_id=?1 AND user_text=?2 AND assistant_text=?3",
                  pending_after_reopen, user, reply, 1);
    require_query(db, "SELECT count(*) FROM r2_log_pending_conversations WHERE event_id=?1",
                  pending_after_reopen, NULL, NULL, 0);
    require_conversation_count(initial_count + 2);

    /* SQLite can report an inserted queue row even when a trigger rewrites it.
       The accepted event transaction must not stage different learning evidence. */
    const char *mutations[] = {
        "CREATE TRIGGER mutate_queue AFTER INSERT ON r2_log_pending_conversations "
        "BEGIN UPDATE r2_log_pending_conversations SET assistant_text='wrong' WHERE event_id=NEW.event_id; END;",
        "CREATE TRIGGER mutate_queue AFTER INSERT ON r2_log_pending_learning "
        "BEGIN UPDATE r2_log_pending_learning SET user_text='wrong' WHERE event_id=NEW.event_id; END;",
        "CREATE TRIGGER mutate_queue AFTER INSERT ON r2_log_pending_learning "
        "BEGIN UPDATE r2_log_pending_learning SET tool_result='' WHERE event_id=NEW.event_id; END;",
        "CREATE TRIGGER mutate_queue AFTER INSERT ON r2_log_pending_self_reports "
        "BEGIN UPDATE r2_log_pending_self_reports SET extraction='wrong' WHERE event_id=NEW.event_id; END;",
        "CREATE TRIGGER mutate_queue AFTER INSERT ON r2_log_pending_self_reports "
        "BEGIN UPDATE r2_log_pending_learning SET assistant_text='wrong' WHERE event_id=NEW.event_id; END;",
        "CREATE TRIGGER mutate_queue AFTER INSERT ON r2_log_pending_self_reports "
        "BEGIN UPDATE r2_log_events SET details='wrong' WHERE id=NEW.event_id; END;",
        "CREATE TRIGGER mutate_queue AFTER INSERT ON r2_log_events "
        "WHEN NEW.event_type='conversation_turn' "
        "BEGIN UPDATE r2_log_events SET event_type='reflection_completed' WHERE id=NEW.id; END;"
    };
    for (size_t i = 0; i < sizeof(mutations) / sizeof(mutations[0]); ++i) {
        sql(db, mutations[i]);
        if (r2_log_conversation_turn_for_learning(user, reply, NULL, 0, NULL, 0, NULL) > 0) {
            fputs("FAIL: rewritten pending evidence was accepted.\n", stderr);
            return 1;
        }
        require_conversation_count(initial_count + 2);
        sql(db, "DROP TRIGGER mutate_queue;");
    }
    int64_t learned = r2_log_conversation_turn_for_learning(user, reply, NULL, 0, NULL, 0, "exact tool result");
    if (learned <= pending_after_reopen) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_pending_learning "
                      "WHERE event_id=?1 AND user_text=?2 AND assistant_text=?3 "
                      "AND tool_result='exact tool result'", learned, user, reply, 1);
    require_query(db, "SELECT count(*) FROM r2_log_pending_self_reports "
                      "WHERE event_id=?1 AND assistant_text=?2 AND extraction IS NULL",
                  learned, reply, NULL, 1);
    require_conversation_count(initial_count + 3);

    const char *extraction = "{\"states\":[]}";
    const char *extraction_mutations[] = {
        "CREATE TRIGGER mutate_extraction AFTER UPDATE OF extraction ON r2_log_pending_self_reports "
        "WHEN NEW.extraction IS NOT NULL BEGIN UPDATE r2_log_pending_self_reports "
        "SET extraction='wrong' WHERE event_id=NEW.event_id; END;",
        "CREATE TRIGGER mutate_extraction AFTER UPDATE OF extraction ON r2_log_pending_self_reports "
        "WHEN NEW.extraction IS NOT NULL BEGIN UPDATE r2_log_pending_self_reports "
        "SET assistant_text='wrong' WHERE event_id=NEW.event_id; END;",
        "CREATE TRIGGER mutate_extraction BEFORE UPDATE OF extraction ON r2_log_pending_self_reports "
        "BEGIN SELECT RAISE(IGNORE); END;"
    };
    for (size_t i = 0; i < sizeof(extraction_mutations) / sizeof(extraction_mutations[0]); ++i) {
        sql(db, extraction_mutations[i]);
        if (r2_log_save_self_report(learned, extraction) == 0) {
            fputs("FAIL: rewritten self-report extraction was accepted.\n", stderr);
            return 1;
        }
        require_query(db, "SELECT count(*) FROM r2_log_pending_self_reports "
                          "WHERE event_id=?1 AND assistant_text=?2 AND extraction IS NULL",
                      learned, reply, NULL, 1);
        sql(db, "DROP TRIGGER mutate_extraction;");
    }
    if (r2_log_save_self_report(learned, extraction) != 0 ||
        r2_log_save_self_report(learned, "{}") == 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_pending_self_reports "
                      "WHERE event_id=?1 AND assistant_text=?2 AND extraction=?3",
                  learned, reply, extraction, 1);
    sql(db, "CREATE TRIGGER rewrite_receipt AFTER INSERT ON r2_log_self_report_records "
            "BEGIN UPDATE r2_log_self_report_records SET child_event_id=NEW.parent_event_id "
            "WHERE parent_event_id=NEW.parent_event_id AND ordinal=NEW.ordinal; END;");
    if (r2_log_inner_state_record("self_assessment", "A recorded fixture state",
                                  reply, 0.5, "fixture", learned, 0) > 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_self_report_records WHERE parent_event_id=?1",
                  learned, NULL, NULL, 0);
    require_query(db, "SELECT count(*) FROM r2_log_events WHERE summary=?2 AND id>?1",
                  learned, "A recorded fixture state", NULL, 0);
    sql(db, "DROP TRIGGER rewrite_receipt;");
    int64_t child = r2_log_inner_state_record("self_assessment", "A recorded fixture state",
                                             reply, 0.5, "fixture", learned, 0);
    if (child <= 0) return 1;
    if (r2_log_inner_state_record("self_assessment", "A recorded fixture state",
                                  reply, 0.5, "fixture", learned, 0) != child ||
        r2_log_inner_state_record("self_assessment", "Different state",
                                  reply, 0.5, "fixture", learned, 0) > 0) return 1;
    sql(db, "UPDATE r2_log_links SET notes='different evidence' "
            "WHERE relationship='extracts_self_state' AND to_event_id IN "
            "(SELECT child_event_id FROM r2_log_self_report_records);");
    if (r2_log_inner_state_record("self_assessment", "A recorded fixture state",
                                  reply, 0.5, "fixture", learned, 0) > 0) return 1;
    sqlite3_stmt *repair = NULL;
    if (sqlite3_prepare_v2(db, "UPDATE r2_log_links SET notes=? WHERE from_event_id=? "
                         "AND to_event_id=? AND relationship='extracts_self_state';",
                         -1, &repair, NULL) != SQLITE_OK ||
        sqlite3_bind_text(repair, 1, reply, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_int64(repair, 2, learned) != SQLITE_OK ||
        sqlite3_bind_int64(repair, 3, child) != SQLITE_OK ||
        sqlite3_step(repair) != SQLITE_DONE) return 1;
    sqlite3_finalize(repair);
    if (r2_log_inner_state_record("self_assessment", "A recorded fixture state",
                                  reply, 0.5, "fixture", learned, 0) != child) return 1;
    sql(db, "CREATE TRIGGER reinsert_ack AFTER DELETE ON r2_log_pending_self_reports "
            "BEGIN INSERT INTO r2_log_pending_self_reports(event_id,assistant_text,extraction) "
            "VALUES(OLD.event_id,OLD.assistant_text,OLD.extraction); END;");
    if (r2_log_ack_self_report(learned) == 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_pending_self_reports "
                      "WHERE event_id=?1 AND assistant_text=?2 AND extraction=?3",
                  learned, reply, extraction, 1);
    require_query(db, "SELECT count(*) FROM r2_log_self_report_records WHERE parent_event_id=?1",
                  learned, NULL, NULL, 1);
    sql(db, "DROP TRIGGER reinsert_ack;");
    if (r2_log_ack_self_report(learned) != 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_pending_self_reports WHERE event_id=?1",
                  learned, NULL, NULL, 0);
    require_query(db, "SELECT count(*) FROM r2_log_self_report_records WHERE parent_event_id=?1",
                  learned, NULL, NULL, 0);
    require_query(db, "SELECT count(*) FROM r2_log_events WHERE id=?1", child, NULL, NULL, 1);

    /* Review content and its association must be exact before commit. */
    sql(db, "CREATE TRIGGER rewrite_review AFTER INSERT ON r2_log_context_reviews "
            "BEGIN UPDATE r2_log_context_reviews SET original_context='wrong' WHERE id=NEW.id; END;");
    if (r2_log_archive_context_review("exact request", "exact source", "exact notes") > 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_context_reviews WHERE request=?2 AND id>?1",
                  0, "exact request", NULL, 0);
    sql(db, "DROP TRIGGER rewrite_review;");
    int64_t review = r2_log_archive_context_review("exact request", "exact source", "exact notes");
    if (review <= 0) return 1;
    sql(db, "CREATE TRIGGER rewrite_review AFTER UPDATE OF conversation_event_id ON r2_log_context_reviews "
            "BEGIN UPDATE r2_log_context_reviews SET conversation_event_id=NULL WHERE id=NEW.id; END;");
    if (r2_log_link_context_review(review, learned) == 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_context_reviews WHERE id=?1 AND conversation_event_id IS NULL",
                  review, NULL, NULL, 1);
    sql(db, "DROP TRIGGER rewrite_review;");
    sql(db, "CREATE TRIGGER rewrite_review AFTER UPDATE OF conversation_event_id ON r2_log_context_reviews "
            "BEGIN UPDATE r2_log_context_reviews SET review_notes='wrong' WHERE id=NEW.id; END;");
    if (r2_log_link_context_review(review, learned) == 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_context_reviews WHERE id=?1 AND conversation_event_id IS NULL AND review_notes=?2",
                  review, "exact notes", NULL, 1);
    sql(db, "DROP TRIGGER rewrite_review;");
    if (r2_log_link_context_review(review, learned) != 0 ||
        r2_log_link_context_review(review, learned) != 0 ||
        r2_log_link_context_review(review, pending_after_reopen) == 0) return 1;
    char *snapshot = r2_log_read_context_review(review);
    if (!snapshot || !strstr(snapshot, "exact source") || !strstr(snapshot, "exact notes")) return 1;
    free(snapshot);
    sql(db, "UPDATE r2_log_context_reviews SET conversation_event_id=-1 WHERE request='exact request';");
    snapshot = r2_log_read_context_review(review);
    if (snapshot) { free(snapshot); return 1; }
    const int64_t speech = r2_log_sensory("speech_transcribed", "Speech fixture", "Exact speech.", "fixture");
    if (speech <= 0) return 1;
    sql(db, "CREATE TRIGGER mutate_turn_link AFTER INSERT ON r2_log_pending_turn_links "
            "BEGIN UPDATE r2_log_pending_turn_links SET target_id=NEW.target_id+100 "
            "WHERE event_id=NEW.event_id AND kind=NEW.kind AND target_id=NEW.target_id; END;");
    if (r2_log_conversation_turn_with_links(user, reply, &speech, 1, NULL, 0) > 0) {
        fputs("FAIL: a rewritten speech link was accepted with the turn.\n", stderr);
        return 1;
    }
    sql(db, "DROP TRIGGER mutate_turn_link;"
            "CREATE TRIGGER requeue_turn_link AFTER DELETE ON r2_log_pending_turn_links "
            "BEGIN INSERT INTO r2_log_pending_turn_links(event_id,kind,target_id) "
            "VALUES(OLD.event_id,OLD.kind,OLD.target_id); END;");
    int64_t spoken = r2_log_conversation_turn_with_links(user, reply, &speech, 1, NULL, 0);
    if (spoken <= 0 || r2_log_replay_conversation_archives() != -1) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_pending_turn_links WHERE event_id=?1",
                  spoken, NULL, NULL, 1);
    require_query(db, "SELECT count(*) FROM r2_log_links WHERE from_event_id=?1 "
                      "AND relationship='speech_was_transcribed_for_turn'", spoken, NULL, NULL, 0);
    sql(db, "DROP TRIGGER requeue_turn_link;"
            "CREATE TRIGGER remove_published_speech AFTER DELETE ON r2_log_pending_turn_links "
            "WHEN OLD.kind=0 BEGIN DELETE FROM r2_log_links WHERE from_event_id=OLD.event_id "
            "AND to_event_id=OLD.target_id AND relationship='speech_was_transcribed_for_turn'; END;");
    if (r2_log_replay_conversation_archives() != -1) {
        fputs("FAIL: replay acknowledged a speech link deleted during acknowledgement.\n", stderr);
        return 1;
    }
    require_query(db, "SELECT count(*) FROM r2_log_pending_turn_links WHERE event_id=?1",
                  spoken, NULL, NULL, 1);
    sql(db, "DROP TRIGGER remove_published_speech;");
    if (r2_log_replay_conversation_archives() != 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_pending_turn_links WHERE event_id=?1",
                  spoken, NULL, NULL, 0);
    require_query(db, "SELECT to_event_id FROM r2_log_links WHERE from_event_id=?1 "
                      "AND relationship='speech_was_transcribed_for_turn'", spoken, NULL, NULL, speech);

    const int64_t retained_review = r2_log_archive_context_review(
        "Review for replay", "Exact diary context", "Exact notes");
    if (retained_review <= 0) return 1;
    sql(db, "CREATE TRIGGER detach_published_review AFTER DELETE ON r2_log_pending_turn_links "
            "WHEN OLD.kind=1 BEGIN UPDATE r2_log_context_reviews SET conversation_event_id=NULL "
            "WHERE id=OLD.target_id; END;");
    int64_t reviewed_turn = r2_log_conversation_turn_with_links(user, reply, &speech, 1, &retained_review, 1);
    if (reviewed_turn <= 0 || r2_log_replay_conversation_archives() != -1) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_pending_turn_links WHERE event_id=?1",
                  reviewed_turn, NULL, NULL, 2);
    require_query(db, "SELECT count(*) FROM r2_log_links WHERE from_event_id=?1",
                  reviewed_turn, NULL, NULL, 0);
    sql(db, "DROP TRIGGER detach_published_review;");
    if (r2_log_replay_conversation_archives() != 0) return 1;
    require_query(db, "SELECT conversation_event_id FROM r2_log_context_reviews WHERE id=?1",
                  retained_review, NULL, NULL, reviewed_turn);

    require_latest_conversation(reviewed_turn, user, reply);

    /* A bounded pass attempts each original identity once; later arrivals
       belong to the next sweep, even when an older publication is blocked. */
    sql(db, "CREATE TRIGGER block_archive BEFORE INSERT ON r2_log_conversations "
            "BEGIN SELECT RAISE(ABORT,'bounded replay fixture'); END;");
    int64_t first_pending = r2_log_conversation_turn("bounded blocked", reply);
    int64_t second_pending = r2_log_conversation_turn("bounded successor", reply);
    if (first_pending <= 0 || second_pending <= first_pending) return 1;
    R2LogReplayCursor cursor = {0};
    if (r2_log_replay_step(R2_LOG_REPLAY_CONVERSATIONS, &cursor, 1,
                           yield_replay_fixture) != 1 || cursor.active) return 1;
    if (r2_log_replay_step(R2_LOG_REPLAY_CONVERSATIONS, &cursor, 1, NULL) != 1 ||
        cursor.after != first_pending || cursor.through != second_pending ||
        !cursor.failed) return 1;
    int64_t late_pending = r2_log_conversation_turn("bounded late arrival", reply);
    if (late_pending <= second_pending) return 1;
    sql(db, "DROP TRIGGER block_archive;");
    if (r2_log_replay_step(R2_LOG_REPLAY_CONVERSATIONS, &cursor, 1,
                           yield_replay_fixture) != 1 || cursor.after != first_pending) return 1;
    if (r2_log_replay_step(R2_LOG_REPLAY_CONVERSATIONS, &cursor, 1, NULL) != -1 ||
        cursor.active) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_pending_conversations WHERE event_id=?1",
                  first_pending, NULL, NULL, 1);
    require_query(db, "SELECT count(*) FROM r2_log_conversations WHERE event_id=?1",
                  second_pending, NULL, NULL, 1);
    require_query(db, "SELECT count(*) FROM r2_log_pending_conversations WHERE event_id=?1",
                  late_pending, NULL, NULL, 1);
    if (r2_log_replay_conversation_archives() != 0) return 1;
    require_query(db, "SELECT count(*) FROM r2_log_conversations WHERE event_id=?1",
                  first_pending, NULL, NULL, 1);
    require_query(db, "SELECT count(*) FROM r2_log_conversations WHERE event_id=?1",
                  late_pending, NULL, NULL, 1);
    const char *quoted_notice = "Literal example:" R2_LOG_CONVERSATION_NOTICE_PREFIX "Example text.";
    int64_t last = r2_log_conversation_turn_with_evidence(quoted_notice, reply,
        NULL, 0, NULL, 0, "Only recorded tool evidence.");
    if (last <= reviewed_turn) return 1;
    require_latest_conversation(last, quoted_notice, reply);
    last = r2_log_conversation_turn_with_notice(user, "Runtime-only notice.", NULL, 0, NULL, 0, NULL);
    if (last <= reviewed_turn) return 1;
    require_latest_conversation(last, user, NULL);
    sql(db, "UPDATE r2_log_conversations SET user_text=CAST(user_text AS BLOB) "
            "WHERE event_id=(SELECT MAX(event_id) FROM r2_log_conversations);");
    require_latest_conversation(-1, NULL, NULL);

    sqlite3_close(db);
    r2_log_shutdown();
    puts("PASS: accepted conversations survived failed archive writes and replayed exactly once during service and after restart.");
    return 0;
}
