/* Exercise the final joined Ollama payload without a model or transport. */
#define main r2_program_main
#include "../r2.c"
#undef main

#include <assert.h>

static void check_budget(size_t wire_bytes, int translated, int cap, int expected)
{
    const int context = 8192;
    const char prior_user[] = "previous user";
    const char prior_reply[] = "previous reply";
    const char current_user[] = "current user";
    const char detail[] = "Details: See dialogue.";
    size_t history_bytes = sizeof(prior_user) + sizeof(prior_reply) +
        sizeof(current_user) - 3U;
    size_t section_bytes = wire_bytes - history_bytes;
    char *section = malloc(section_bytes + 1);
    assert(section && section_bytes > sizeof(detail));
    memset(section, 'a', section_bytes);
    memcpy(section + section_bytes - sizeof(detail) + 1, detail, sizeof(detail));

    struct json_object *sections = json_object_new_array();
    assert(sections);
    assert(ollama_json_append_message(sections, "system", section, section_bytes, NULL, NULL) == 0);
    assert(ollama_json_append_message(sections, "user", prior_user, sizeof(prior_user) - 1, NULL, NULL) == 0);
    assert(ollama_json_append_message(sections, "assistant", prior_reply, sizeof(prior_reply) - 1, NULL, NULL) == 0);
    assert(ollama_json_append_message(sections, "user", current_user, sizeof(current_user) - 1, NULL, NULL) == 0);
    int reply_budget = 700;
    int omitted = -1;
    struct json_object *messages = ollama_fit_chat_messages(sections, translated, 0, 0,
        context, r2_text_input_bytes(context, reply_budget), cap, &reply_budget, &omitted);
    if (!messages || omitted || reply_budget != expected) {
        fprintf(stderr, "wire=%zu translated=%d cap=%d reply=%d expected=%d omitted=%d\n",
            wire_bytes, translated, cap, reply_budget, expected, omitted);
        abort();
    }
    assert(!strcmp(json_object_to_json_string_ext(messages, JSON_C_TO_STRING_PLAIN),
                   json_object_to_json_string_ext(sections, JSON_C_TO_STRING_PLAIN)));
    size_t charged = 0;
    assert(ollama_chat_input_bytes(messages, translated ? 64U : 0U, &charged) == 0);
    assert(charged <= r2_text_input_bytes(context, reply_budget));
    json_object_put(messages);
    json_object_put(sections);
    free(section);
}

int main(void)
{
    check_budget(22194, 0, 1400, 744);
    check_budget(22163, 0, 1400, 754);
    check_budget(22194, 0, 720, 720);
    check_budget(22194, 0, 0, 700);
    check_budget(22336, 0, 1400, 700);
    check_budget(22194, 1, 1400, 664);
    puts("Ollama overlap wire-budget cases passed.");
    return 0;
}
