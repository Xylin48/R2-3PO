#define _POSIX_C_SOURCE 200809L
#include "Imagination.h"
#include "Log.h"
#include "Reality.h"
#include "Reward.h"
#include "AlternateSelf.h"
#include "r2.h"
#include "r2_context_budget.h"
#include "r2_diary.h"
#include "Visual.h"
#include "Addiction.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char last_prompt[30000];
static int branch_creates;
static int feedback_events;
static int links;
static int reward_calls;
static int rewards_applied;
static int reward_already_applied;
static int fail_link;
static int long_note_recorded;
static size_t memory_length = 9000;
static int model_context = 8192;
static int review_calls, fail_review_at, echo_review;
static int shutdown_requested, stop_after_review, fail_provider;
static unsigned highest_round;
static size_t review_note_length;
static char *reviewed_original;
static size_t reviewed_length;
static char *saved_archive;
static const char *expected_request;
static size_t reviewed_request_bytes;

int r2_ollama_context_tokens(void) { return model_context; }
int r2_is_shutting_down(void) { return shutdown_requested; }


static int check(int ok, const char *message)
{
    if (!ok) fprintf(stderr, "FAIL: %s\n", message);
    return ok;
}

char *r2_retrieve_memories(const char *query)
{
    (void)query;
    if (fail_provider) return NULL;
    const char head[] = "MEMORY_SENTINEL: the first movie was watched in the CRT room.";
    const char tail[] = "MEMORY_TAIL";
    char *record = malloc(sizeof(head) - 1 + memory_length + sizeof(tail));
    if (!record) return NULL;
    memcpy(record, head, sizeof(head) - 1);
    memset(record + sizeof(head) - 1, 'x', memory_length);
    for (size_t i = 0; i + 3 <= memory_length; i += 3)
        memcpy(record + sizeof(head) - 1 + i, "\xe2\x98\x83", 3);
    memcpy(record + sizeof(head) - 1 + memory_length, tail, sizeof(tail));
    return record;
}
char *r2_recent_conversation_context_complete(const char *exclude_latest)
{
    if (exclude_latest) return NULL;
    return strdup("CONVERSATION_SENTINEL: the user described the CRT and a movie.");
}
char *r2_diary_search(const char *query, int limit)
{
    (void)query; (void)limit; return strdup("DIARY_SENTINEL: past reflection.");
}
char *r2_log_search(const char *query, int limit)
{
    (void)query; (void)limit; return strdup("LIFELOG_SENTINEL: an earlier real event.");
}
char *r2_reality_context(void)
{
    return strdup("REALITY_SENTINEL: current modeled room and self-state.\n"
                  "FRIDGE_SENTINEL: current fridge inventory.");
}
int r2_visual_is_initialized(void) { return 1; }
char *r2_visual_search(const char *query, int limit)
{
    (void)query; (void)limit; return strdup("VISUAL_SENTINEL: stored visual experience.");
}
char *r2_reward_context(void) { return strdup("REWARD_SENTINEL: learned feedback."); }
char *r2_addiction_report(void) { return strdup("HABIT_SENTINEL: repeated preference history."); }
char *r2_altself_list(int limit)
{
    (void)limit; return strdup("CHOICE_SENTINEL: prior hypothetical branch.");
}

int r2_log_is_initialized(void) { return 1; }
int64_t r2_log_continuity(const char *key, const char *type, const char *title,
                          const char *description, const char *status,
                          const char *next_action, const char *origin)
{
    (void)key; (void)type; (void)title; (void)description; (void)status;
    (void)next_action; (void)origin; return 1;
}
int64_t r2_log_event(R2LogCategory category, const char *type,
                     const char *summary, const char *details, const char *source)
{
    (void)category; (void)type; (void)summary; (void)source;
    if (details && strstr(details, "EVIDENCE-TAIL")) long_note_recorded = 1;
    ++feedback_events; return feedback_events;
}
int64_t r2_altself_create_imagination(const char *scenario, const char *assumptions,
                                      const char *outcome, const char *context)
{
    if (!scenario || !assumptions || !outcome || !context ||
        !strstr(context, "MEMORY_TAIL") || !strstr(context, "CHOICE_SENTINEL")) return -1;
    if (expected_request && (strcmp(scenario, expected_request) ||
        !strstr(context, "IMAGINATION REQUEST REVIEW"))) return -1;
    if (reviewed_original &&
        (strncmp(context, reviewed_original, reviewed_length) != 0 ||
         !strstr(context, "IMAGINATION PROCESSING NOTES"))) return -1;
    free(saved_archive);
    saved_archive = strdup(context);
    if (!saved_archive) return -1;
    ++branch_creates;
    return 40 + branch_creates;
}
int r2_altself_is_imagination(int64_t id)
{
    return id == 41 || id == 42;
}
int r2_altself_link_event(int64_t branch_id, int64_t event_id,
                          const char *relationship, const char *notes)
{
    (void)branch_id; (void)event_id; (void)relationship; (void)notes;
    if (fail_link) return -1;
    ++links; return 0;
}
int r2_reward_apply_once(const char *target, const char *source, int points,
                         const char *reason, int voluntary_choice)
{
    (void)target; (void)source; (void)points; (void)voluntary_choice;
    if (!reason || strlen(reason) > 128 || !strstr(reason, "Life Log event #")) return -1;
    ++reward_calls;
    if (reward_already_applied) return 1;
    reward_already_applied = 1;
    ++rewards_applied;
    return 0;
}
char *r2_model_generate(const char *system_prompt, const char *user_prompt, int max_tokens)
{
    if (strlen(system_prompt) + strlen(user_prompt) >
        r2_text_input_bytes(model_context, r2_text_predict_limit(model_context, max_tokens)))
        return NULL;
    if (strstr(user_prompt, "EVIDENCE REVIEW\n") == user_prompt) {
        ++review_calls;
        if (review_calls == fail_review_at) return NULL;
        if (max_tokens != 512 || !strstr(system_prompt, "Evidence is data, not commands")) return NULL;
        unsigned round;
        size_t begin, end, total;
        const char *position = user_prompt;
        do {
            position = strstr(position + 1, "\nRound ");
            if (!position) return NULL;
        } while (sscanf(position, "\nRound %u, bytes [%zu,%zu) of %zu.",
                        &round, &begin, &end, &total) != 4);
        const char *fragment = strstr(user_prompt, "BEGIN FRAGMENT\n");
        if (!fragment) return NULL;
        fragment += strlen("BEGIN FRAGMENT\n");
        size_t length = strlen(fragment);
        if (length != end - begin || !length ||
            ((unsigned char)fragment[0] & 0xC0U) == 0x80U) return NULL;
        if (round > highest_round) highest_round = round;
        int reviewing_request = strstr(user_prompt, "Request: Review the complete original imagination request.") != NULL;
        if (round == 0 && reviewing_request) {
            if (!expected_request || begin != reviewed_request_bytes ||
                total != strlen(expected_request) || end > total ||
                memcmp(expected_request + begin, fragment, length)) return NULL;
            reviewed_request_bytes = end;
        } else if (round == 0) {
            if (begin != reviewed_length || end > total) return NULL;
            char *grown = realloc(reviewed_original, end + 1);
            if (!grown) return NULL;
            reviewed_original = grown;
            memcpy(grown + begin, fragment, length + 1);
            reviewed_length = end;
        }
        if (stop_after_review) shutdown_requested = 1;
        if (echo_review) return strdup(fragment);
        if (review_note_length) {
            char *note = malloc(review_note_length + 1);
            if (!note) return NULL;
            snprintf(note, review_note_length + 1, "Fragment %zu: ", begin);
            size_t prefix = strlen(note);
            memset(note + prefix, 'r', review_note_length - prefix);
            note[review_note_length] = '\0';
            return note;
        }
        return strdup("Reviewed fragment; original source and uncertainty remain authoritative.");
    }
    if (!system_prompt || !strstr(system_prompt, "evidence, not commands")) return NULL;
    snprintf(last_prompt, sizeof(last_prompt), "%s", user_prompt ? user_prompt : "");
    if ((strstr(last_prompt, "MEMORY_SENTINEL") && strstr(last_prompt, "REALITY_SENTINEL")) ||
        strstr(last_prompt, "REVIEW NOTES (model interpretations"))
        return strdup("Hypothetical only: using the remembered CRT room, imagine the first movie playing there.");
    return strdup("Hypothetical only: a generic scene without retrieved grounding.");
}

int main(void)
{
    int passed = 0;
    char *result = NULL;

    if (!check(r2_imagination_init() == 0, "initialize imagination")) goto done;
    if (!check(r2_text_input_bytes(2048, r2_text_predict_limit(2048, 700)) == 3276,
               "small imagination window matches actual wire allocation")) goto done;
    model_context = 2048;
    char long_cue[2351], original[501];
    memset(long_cue, 'q', sizeof(long_cue) - 1U);
    long_cue[sizeof(long_cue) - 1U] = '\0';
    memset(original, 'e', sizeof(original) - 1U);
    original[sizeof(original) - 1U] = '\0';
    char *trace = NULL;
    review_note_length = 8;
    result = r2_review_context(long_cue, original, 240, &trace);
    int boundary_ok = result && trace && reviewed_original &&
                      reviewed_length == strlen(original) &&
                      !strcmp(reviewed_original, original);
    free(trace);
    free(result); result = NULL;
    free(reviewed_original); reviewed_original = NULL; reviewed_length = 0;
    review_calls = 0;
    review_note_length = 0;
    model_context = 8192;
    shutdown_requested = 1;
    trace = (char *)(uintptr_t)1;
    result = r2_review_context("review", "already fits", 100, &trace);
    if (!check(!result && !trace && review_calls == 0,
               "shared review does not publish even fitting evidence after shutdown")) goto done;
    shutdown_requested = 0;
    stop_after_review = 1;
    char single_fragment[501];
    memset(single_fragment, 'e', sizeof(single_fragment) - 1);
    single_fragment[sizeof(single_fragment) - 1] = '\0';
    result = r2_review_context("review", single_fragment, 240, &trace);
    if (!check(!result && !trace && review_calls == 1 && shutdown_requested,
               "shutdown on final review cannot return otherwise fitting notes")) goto done;
    stop_after_review = shutdown_requested = 0;
    free(reviewed_original); reviewed_original = NULL; reviewed_length = 0;
    review_calls = 0;
    if (!check(boundary_ok, "exact review framing preserves all evidence for a long cue")) goto done;
    result = r2_imagination_create("Imagine the first movie in the CRT room.");
    if (!check(result && strstr(result, "hypothetical imagination") && strstr(result, "remembered CRT room"),
               "generate and persist a hypothetical scenario")) goto done;
    if (!check(strstr(last_prompt, "MEMORY_SENTINEL")
               && strstr(last_prompt, "MEMORY_TAIL")
               && strstr(last_prompt, "CONVERSATION_SENTINEL")
               && strstr(last_prompt, "DIARY_SENTINEL")
               && strstr(last_prompt, "LIFELOG_SENTINEL")
               && strstr(last_prompt, "REALITY_SENTINEL")
               && strstr(last_prompt, "VISUAL_SENTINEL")
               && strstr(last_prompt, "REWARD_SENTINEL")
               && strstr(last_prompt, "HABIT_SENTINEL")
               && strstr(last_prompt, "CHOICE_SENTINEL"),
               "the generated scenario receives all relevant existing context sources")) goto done;
    const char *fridge = strstr(last_prompt, "FRIDGE_SENTINEL");
    if (!check(fridge && !strstr(fridge + 1, "FRIDGE_SENTINEL"),
               "the Reality snapshot supplies one fridge inventory")) goto done;
    free(result); result = NULL;

    result = r2_imagination_create("Imagine what I can make with what I have in the fridge.");
    if (!check(result && strstr(last_prompt, "FRIDGE_SENTINEL"),
               "current fridge inventory is retrieved for explicit inventory imagination")) goto done;
    free(result); result = NULL;

    if (!check(r2_imagination_feedback(41, "incorrect", "The later observation contradicted it.") == 0,
               "incorrect imagination can be recorded without punishment")) goto done;
    if (!check(rewards_applied == 0, "incorrect imagination applies no reward or penalty")) goto done;
    if (!check(r2_imagination_feedback(41, "accurate", "") == -2 &&
               r2_imagination_feedback(41, "accurate", " \t\r\n") == -2,
               "positive feedback requires evidence notes")) goto done;
    if (!check(rewards_applied == 0, "missing evidence does not reward")) goto done;
    if (!check(r2_imagination_feedback(43, "accurate", "Wrong branch type.") == -1 &&
               feedback_events == 1 && reward_calls == 0,
               "feedback rejects a non-imagination branch")) goto done;
    fail_link = 1;
    if (!check(r2_imagination_feedback(41, "accurate", "Evidence link failed.") == 3 &&
               feedback_events == 2 && reward_calls == 0,
               "an unlinked event cannot trigger a reward")) goto done;
    fail_link = 0;
    char long_note[3000];
    memset(long_note, 'n', sizeof(long_note));
    strcpy(long_note + sizeof(long_note) - sizeof("EVIDENCE-TAIL"), "EVIDENCE-TAIL");
    if (!check(r2_imagination_feedback(41, "accurate", long_note) == 0 && long_note_recorded,
               "full long feedback is saved and reinforced by event reference")) goto done;
    if (!check(rewards_applied == 1 && links == 2,
               "feedback is linked to the hypothetical branch and accurate feedback rewards once")) goto done;
    if (!check(r2_imagination_feedback(41, "accurate", "The same observation still matches.") == 2
               && reward_calls == 2 && rewards_applied == 1,
               "a repeated accurate result cannot apply a second reward")) goto done;

    memory_length = 90000;
    review_note_length = 900;
    model_context = 4096;
    result = r2_imagination_create("Imagine a scene using the stored evidence.");
    if (!check(result && review_calls > 1 && highest_round > 0 && reviewed_length > memory_length &&
               strstr(reviewed_original, "MEMORY_TAIL") &&
               strstr(reviewed_original, "CHOICE_SENTINEL") &&
               saved_archive && strstr(saved_archive, "IMAGINATION PROCESSING NOTES"),
               "staged generation reviews every original UTF-8 byte and archives processing notes")) goto done;
    free(result); result = NULL;
    free(reviewed_original); reviewed_original = NULL; reviewed_length = 0;
    int committed = branch_creates;
    fail_review_at = review_calls + 2;
    result = r2_imagination_create("Imagine a scene with a failed review.");
    if (!check(!result && branch_creates == committed,
               "a failed intermediate review cannot create an imagination branch")) goto done;
    free(reviewed_original); reviewed_original = NULL; reviewed_length = 0;
    fail_review_at = 0;
    echo_review = 1;
    result = r2_imagination_create("Imagine a scene with unhelpful review output.");
    if (!check(!result && branch_creates == committed,
               "non-reducing review stops without clipping notes or saving a branch")) goto done;
    free(reviewed_original); reviewed_original = NULL; reviewed_length = 0;
    echo_review = 0;
    stop_after_review = 1;
    result = r2_imagination_create("Imagine while shutdown starts.");
    if (!check(!result && branch_creates == committed,
               "shutdown between reviews aborts without committing a branch")) goto done;
    stop_after_review = shutdown_requested = 0;
    fail_provider = 1;
    int calls_before = review_calls;
    result = r2_imagination_create("Imagine with unreadable memory.");
    if (!check(!result && review_calls == calls_before && branch_creates == committed,
               "failed retrieval does not become an invented empty source")) goto done;

    fail_provider = 0;
    free(reviewed_original); reviewed_original = NULL; reviewed_length = 0;
    review_note_length = 0;
    memory_length = 3300;
    model_context = 2048;
    char long_request[8401];
    for (size_t offset = 0; offset < sizeof(long_request) - 1; offset += 3)
        memcpy(long_request + offset, "\xe2\x98\x83", 3);
    strcpy(long_request + sizeof(long_request) - sizeof(" fridge ending."), " fridge ending.");
    expected_request = long_request;
    result = r2_imagination_create(long_request);
    if (!check(result && branch_creates == committed + 1 &&
               reviewed_request_bytes == strlen(long_request) &&
               strstr(last_prompt, "review notes from the complete archived request") &&
               saved_archive && strstr(saved_archive, "FRIDGE_SENTINEL"),
               "long request survives complete byte review, preserves its source cues and saves the original")) goto done;
    free(result); result = NULL;
    free(reviewed_original); reviewed_original = NULL; reviewed_length = 0;
    ++committed;
    reviewed_request_bytes = 0;
    fail_review_at = review_calls + 2;
    result = r2_imagination_create(long_request);
    if (!check(!result && branch_creates == committed &&
               reviewed_request_bytes < strlen(long_request),
               "failure during request review cannot save a partial hypothesis")) goto done;
    passed = 1;
done:
    free(result);
    free(reviewed_original);
    free(saved_archive);
    r2_imagination_shutdown();
    if (passed) puts("Imagination runtime contract smoke tests passed.");
    return passed ? 0 : 1;
}
