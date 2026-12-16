"""Opt-in V40 scripted scenario plan and observed model-input evidence.

This measures context supplied to the model, not correctness of its scripted reply.
"""

HISTORICAL = {
    0: ("The Ternwick compass was stored in the blue drawer.",
        "I recorded the Ternwick compass observation."),
    1: ("The Ternwick wrench was stored beside the cedar clamp.",
        "I recorded the Ternwick wrench observation."),
}
SCENARIOS = (
    ("greeting", "Hello R2, good morning."),
    ("new_experience", "Today I repaired the copper latch."),
    ("follow_up", "What did I just tell you?"),
    ("archive_recall", "Where was the Ternwick compass stored?"),
    ("ambiguous_recall", "What did I tell you about Ternwick?"),
    ("modeled_state", "What is in your pockets right now?"),
)


def scenario_plan(turns, enabled):
    if type(turns) is not int or turns < (len(SCENARIOS) if enabled else 1):
        raise ValueError("scenario workload needs at least six turns")
    plan = []
    for i in range(turns):
        marker = f"Mixed foreground turn {i:08d}."
        kind, prompt = SCENARIOS[i % len(SCENARIOS)] if enabled else ("generic", "")
        plan.append((kind, f"{marker} {prompt}" if enabled else marker))
    return plan


def historical_sources(rows, ids):
    sources = {}
    for slot, pair in HISTORICAL.items():
        matches = [event for event in ids if tuple(rows[event][-2:]) == pair]
        if len(matches) != 1:
            raise ValueError("scenario historical source identity differs")
        sources[slot] = {"event": matches[0], "user": pair[0], "reply": pair[1]}
    return sources


def scenario_receipt(messages, plan, index, sources, reply):
    kind, marker = plan[index]
    dialogue = [(m["role"], m["content"]) for m in messages if m["role"] != "system"]
    system = [m["content"] for m in messages if m["role"] == "system"]
    checks = {"current_user": bool(dialogue) and dialogue[-1] == ("user", marker)}
    evidence = []
    if kind == "follow_up":
        checks["previous_exact_turn"] = dialogue[-3:] == [
            ("user", plan[index - 1][1]), ("assistant", reply), ("user", marker)]
    if kind in ("archive_recall", "ambiguous_recall"):
        for slot in (0, 1) if kind == "ambiguous_recall" else (0,):
            source = sources[slot]
            present = any(source["user"] in item and source["reply"] in item for item in system)
            checks[f"source_{slot}_text_pair"] = present
            evidence.append({**source, "text_pair_in_system": present})
    if kind == "modeled_state":
        checks["modeled_pocket_context"] = any(
            "PERSISTENT REALITY CONTEXT" in item and "POCKETS" in item.upper() for item in system)
    return {"kind": kind, "checks": checks, "passed": all(checks.values()),
            "native_sources": evidence, "actual_messages": messages,
            "scope": "scripted request context; native IDs identify fixture rows, not model-bound attribution"}


def scenario_coverage(requests, turns):
    plan = scenario_plan(turns, True)
    if len(requests) != len(plan):
        return False
    return all(r.get("marker") == marker and r.get("scenario", {}).get("kind") == kind
               and r["scenario"].get("passed") is True
               for r, (kind, marker) in zip(requests, plan))
