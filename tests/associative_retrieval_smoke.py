#!/usr/bin/env python3
"""Guard the model-assisted associative retrieval path without requiring Ollama."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
core = (ROOT / "r2.c").read_text(encoding="utf-8")

def require(ok: bool, message: str) -> None:
    if not ok:
        print(f"FAIL: {message}", file=sys.stderr)
        raise SystemExit(1)
    print(f"PASS: {message}")

helper_start = core.find("static char *r2_build_associative_search_query(")
helper_end = core.find("static char *chat_with_relevant_memories(", helper_start)
require(helper_start >= 0 and helper_end > helper_start,
        "an isolated associative query planner exists before normal retrieval")
helper = core[helper_start:helper_end]
require(
    "ollama_chat_with_limit(" in helper
    and "Do NOT answer the user" in helper
    and "natural paraphrases" in helper,
    "the local model interprets message meaning into paraphrase cues rather than relying on a recall trigger phrase",
)
require(
    "current-user identity" in helper
    and "linked Life Log records" in helper
    and "Do not assume any " in helper
    and "particular relationship" in helper,
    "identity questions retrieve generic relationship evidence without hardcoding who the user is",
)

keyword_start = core.index("static size_t extract_memory_keywords(")
keyword_end = core.index("static char *r2_build_associative_search_query(", keyword_start)
keyword_block = core[keyword_start:keyword_end]
require(
    '{"mother", "mom"}' not in keyword_block
    and '{"mother", "mommy"}' not in keyword_block
    and '{"mother", "mama"}' not in keyword_block
    and '{"father", "dad"}' not in keyword_block
    and '{"parent", "mother"}' not in keyword_block
    and '{"parent", "father"}' not in keyword_block
    and '{"remember", "recall"}' in keyword_block,
    "relationship identity is not inferred through hard-coded keyword aliases; generic recall retrieval remains available",
)

require(
    "original user text remains unchanged" in helper
    and "r2_reply_sanitize(generated)" in helper,
    "generated retrieval cues are treated as search input only and sanitized",
)
builder_start = core.find("static char *chat_with_relevant_memories(")
builder_end = core.find("/* ============================================================\n   STRING HELPERS", builder_start)
builder = core[builder_start:builder_end]
require(
    "r2_build_associative_search_query(query ? query : \"\")" in builder
    and "r2_associative_query_cache_lookup(query)" in helper
    and "r2_associative_query_cache_store(query, combined)" in helper,
    "semantic retrieval cues are reused across retries instead of repeating planner inference",
)
impl_start = core.find("static char *r2_talk_impl(const char *message, int64_t *turn_event_id_out)")
impl_end = core.find("char *r2_talk(const char *message)", impl_start)
turn_impl = core[impl_start:impl_end]
require(
    "r2_associative_query_cache_clear();" in turn_impl
    and turn_impl.find("r2_associative_query_cache_clear();")
        < turn_impl.find("chat_with_relevant_memories(message)"),
    "the associative plan cache resets before each new foreground turn",
)
require(
    "get_relevant_memories_with_spans(associative_query, memory_limit, SIZE_MAX," in builder
    and "extract_memory_keywords(associative_query, keywords)" in builder,
    "generated associations are used to search persistent memory and Life Log history",
)

rank_start = core.find("static int r2_memory_has_keyword(")
rank_end = core.find("static char *get_relevant_memories_with_spans(", rank_start)
require(
    rank_start >= 0 and rank_end > rank_start
    and "isalnum((unsigned char)match[-1])" in core[rank_start:rank_end]
    and "isalnum((unsigned char)match[length])" in core[rank_start:rank_end],
    "memory cues use whole-token boundaries instead of substring collisions",
)
memory_start = core.find("static char *get_relevant_memories_with_spans(")
memory_end = core.find("\nstatic ", memory_start + 1)
memory_ranker = core[memory_start:memory_end]
require(
    "keyword_length >= 9 ? 4" in memory_ranker
    and "keyword_length >= 6 ? 2 : 1" in memory_ranker
    and "matched_keywords - 1" in memory_ranker,
    "specific concepts and multi-cue coverage receive more weight than short generic overlaps",
)
require(
    "char *memory_copy = strdup(memory);" in memory_ranker
    and "char *category_copy = strdup(category);" in memory_ranker
    and "char *updated_copy = strdup(updated);" in memory_ranker
    and "char *saved_copy = strdup(saved);" in memory_ranker
    and "if (!memory_copy || !category_copy || !updated_copy || !saved_copy)" in memory_ranker
    and "free(memory_copy);" in memory_ranker
    and "free(category_copy);" in memory_ranker
    and "free(updated_copy);" in memory_ranker
    and "free(saved_copy);" in memory_ranker
    and "candidates[insert_at].updated_at = updated_copy;" in memory_ranker
    and "candidates[insert_at].first_saved = saved_copy;" in memory_ranker,
    "allocation failure cannot put a partially initialized record into ranking or result formatting",
)
ranked_scan = memory_ranker.split("\n    } else {", 1)[0]
require(
    "calloc((size_t)limit, sizeof(*candidates))" in ranked_scan
    and "if (insert_at >= (size_t)limit)" in ranked_scan
    and "candidates[insert_at].score = score;" in ranked_scan
    and "candidates[j].score >" not in ranked_scan
    and '"ORDER BY updated_at DESC"' not in ranked_scan,
    "keyword ranking retains only top results and avoids quadratic C and full-table SQL sorts",
)
require(
    "r2_collect_diary_messages(" in builder and "r2_collect_visual_messages(" in builder
    and "r2_diary_visit_search" in core and "r2_visual_visit_search" in core,
    "the same associations also search the separate diary and visual experience stores",
)
association_start = core.find("static R2AssociationResult r2_collect_associated_rows(")
association_end = core.find("static pthread_mutex_t r2_associative_query_cache_lock", association_start)
association_search = core[association_start:association_end] if association_start >= 0 and association_end > association_start else ""
require(
    "#define R2_ASSOCIATION_CUE_LIMIT 6" in core
    and "#define R2_ASSOCIATION_ROWS_PER_CUE 2" in core
    and "#define R2_ASSOCIATION_RECENT_VISUAL_LIMIT 3" in core
    and "searches < R2_ASSOCIATION_CUE_LIMIT" in association_search
    and "r2_collect_associated_rows(keywords, keyword_count, r2_diary_visit_search" in association_search
    and "r2_collect_associated_rows(keywords, keyword_count, search" in association_search
    and "include_recent, r2_visual_visit_search, r2_visual_visit_recent," in association_search
    and "int probe_limit = (int)selection->count + R2_ASSOCIATION_ROWS_PER_CUE + 1;" in association_search
    and "search_fn(keywords[i], probe_limit," in association_search
    and "int probe_limit = (int)first + R2_ASSOCIATION_RECENT_VISUAL_LIMIT + 1;" in association_search
    and "recent(probe_limit, r2_history_append_bounded_row, &bounded)" in association_search
    and "selection->count = before_count;" in association_search
    and "selection->length = before_length;" in association_search
    and "topic_rc == R2_ASSOCIATION_UNAVAILABLE" in association_search
    and "bounded->selection->incomplete = 1" in core
    and "r2_history_append_messages(&selection" in association_search
    and "diary_unavailable = diary_rc != 0 || diary_incomplete;" in builder
    and "visual_unavailable = visual_rc != 0 || visual_incomplete;" in builder,
    "diary and visual retrieval retain complete selected records and report bounded matches",
)
life_history_start = core.index("static void r2_collect_life_history(")
life_history_end = core.index("static size_t r2_activity_cues(", life_history_start)
life_history = core[life_history_start:life_history_end]
require(
    "selection->unsearched_cues = 1;" in association_search
    and "r2_history_keyword_searchable(keywords[i])" in life_history
    and "selection->unsearched_cues = 1;" in life_history
    and "life_history.unsearched_cues" in builder
    and "ASSOCIATIVE SEARCH COVERAGE (historical search metadata)" in builder
    and "diary_unavailable = diary_rc != 0 || diary_incomplete;" in builder,
    "unsearched cues remain optional search metadata without displacing archive reviews",
)
require(
    "RELATED DIARY REFLECTIONS" in association_search and "RELATED VISUAL EXPERIENCES" in association_search,
    "diary and visual evidence is labeled as historical context rather than current fact",
)
require(
    "message_add(\"user\", message)" in core
    and "r2_wrap_retrieved_context(evidence[i]," in builder
    and "CURRENT TURN RETRIEVED CONTEXT (associated historical evidence" in core,
    "the original user message remains a separate authoritative turn",
)
require(
    "#define R2_TURN_MEMORY_LIMIT 10" in core
    and "r2_bound_context_records" not in builder
    and "#define R2_TURN_HISTORY_SEARCHES 12" in core,
    "ordinary turns select substantial memory/history record counts without clipping selected text",
)
require(
    "#define OLLAMA_MAX_SYSTEM_TOTAL_CHARS 42000" in core
    and "#define OLLAMA_MAX_TOTAL_CHARS 48000" in core
    and "#define OLLAMA_MAX_RECENT_MESSAGES 16" in core,
    "the payload window is expanded so the larger retrieval budget can actually reach the model",
)
print("R2 associative retrieval smoke test passed.")
