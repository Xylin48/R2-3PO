#!/usr/bin/env python3
"""Guard the final retrieval-context budget after all evidence sources are appended."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
core = (ROOT / "r2.c").read_text(encoding="utf-8")

start = core.find("static char *chat_with_relevant_memories(")
end = core.find("\n}\n", start)
if start < 0 or end < 0:
    raise SystemExit("Could not isolate chat_with_relevant_memories().")
body = core[start:end + 3]

def require(condition: bool, message: str) -> None:
    if not condition:
        print(f"FAIL: {message}", file=sys.stderr)
        raise SystemExit(1)
    print(f"PASS: {message}")

require("r2_bound_context_records" not in body and "final_context_limit" not in body,
        "selected evidence is not clipped by intermediate character caps")
require("r2_collect_diary_messages(" in body and "r2_collect_visual_messages(" in body
        and "r2_history_append_messages(&selection" in core
        and "r2_collect_original_archive_messages(" in body,
        "diary, visual and original archive records use checked complete allocations")
require("r2_vision_current_frame_base64(&camera)" in core
        and "r2_vision_media_current_frame_base64(&media)" in core
        and "r2_visual_describe_encoded_frame(" in core,
        "camera and media frames are translated into evidence independently from historical records")
# Inspect the finished Llama messages before dispatching any model request.
measure_start = core.index("static int ollama_chat_input_bytes(")
fit_start = core.index("static struct json_object *ollama_fit_chat_messages(", measure_start)
fit_end = core.index("\n}\n", fit_start)
measure = core[measure_start:fit_start]
fit = core[fit_start:fit_end]
pack_start = core.index("struct json_object *chat_messages = ollama_fit_chat_messages(")
pack_end = core.index("const char *payload = json_object_to_json_string_ext(root", pack_start)
pack = core[pack_start:pack_end]
require("int translated_visual_inputs = 0;" in core
        and "if (visual_count)" in core
        and "translated_visual_inputs = 1;" in core
        and "if (translated)" in fit,
        "only appended live visual evidence or availability notices trigger the extra fitting pass")
require("json_object_array_length(messages)" in measure
        and "json_object_get_string_len(content)" in measure
        and "*total += bytes + template_bytes;" in measure
        and "ollama_chat_input_bytes(messages, translated ? 64U : 0U, &bytes)" in fit
        and "bytes <= text_budget" in fit
        and "r2_fit_complete_input(bytes, num_ctx, num_predict)" in fit
        and 'ollama_json_object_add_checked(request_options, "num_predict"' in pack
        and "json_object_put(arr);" in pack,
        "full translated observations are measured against context with the established allowance")
require("active_foreground_turn && ollama_foreground_turn_mode && !requested" in core
        and "errno != E2BIG || !optional_count" in fit
        and "json_object_array_del_idx(sections, optional_start, optional_count)" in fit
        and "serialized_current_user -= optional_visual_count" in pack,
        "over-budget incidental observations can be omitted without discarding the foreground text")

require("r2_required_visual_inference_bytes(" in core
        and "wire_messages * 64U" in core
        and "visual_bytes ? 64U : 0U" in core
        and "r2_admit_required_visual(msgs, count, current_user_index" in core
        and core.index("ollama_collect_required_visual(explicit_requested") <
            core.index("r2_order_inference_messages(\n        msgs, include, count")
        and "ollama_admit_incidental_visual(arr, explicit_incidental, actual_input_budget)" in core,
        "explicit observations and unavailable-source notices reserve exact wire overhead before whole-history admission")

require("r2_add_inference_message_bytes(&required, &system_count" in core
        and "size_t separator = system && *system_count ? 2U : 0U;" in core
        and "used += n + separator;" in core,
        "required and optional text allocation includes the actual system-section delimiter")

require(0 <= body.find("if (life_history.count)") < body.find("size_t base_count")
        and "r2_history_append_messages(&life_history, 0," in body,
        "complete Life Log evidence is assembled before prompt construction")
require("r2_preserve_inference_units(msgs, count" in core
        and "Complete instructions, selected recall and current turn require" in core,
        "final inference preserves complete selected messages or rejects insufficient configured capacity")

budget_start = core.find("static R2SystemContextBudget r2_compute_system_context_budget(")
budget_end = core.find("\n}\n", budget_start)
if budget_start < 0 or budget_end < 0:
    raise SystemExit("Could not locate the prompt-budget allocator.")
budget = core[budget_start:budget_end + 3]
require("budget.retrieval_reserve = share + (remainder > 2 ? 1 : 0);" in budget,
        "the serializer explicitly reserves a share for current-turn retrieval")
require("budget.capabilities_reserve = share;" in budget,
        "the serializer reserves space for capability instructions after active-turn evidence")
require("r2_compute_system_context_budget(system_budget, override_length)" in core,
        "the actual Ollama serializer uses the tested prompt-budget allocator")
require("message_add_system_prompt_sections_locked() != 0" in core,
        "the static identity and capability prompts are split before runtime budgeting")
require("capability_context=%d" in core and "audit_capability_context = 1" in core,
        "prompt audit reports whether capability instructions survived serialization")
require("size_t category_remaining = reality_reserve > reality_used" in core
        and "reality_used += length;" in core,
        "provisional allocation still measures live Reality separately")
require("Keep the user's text byte-for-byte intact." in body
        and 'copy[context_index++] = (Message){.role = "system", .content = wrapped};' in body
        and "memcpy(copy + context_index, life_rows, life_count * sizeof(*copy));" in body,
        "retrieval preserves the user's actual message separately")
print("Final retrieved-context budget regression passed.")
