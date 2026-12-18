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


RESTART_SCENARIOS = (
    ("restart_archive_recall", "Where was the Ternwick compass stored?"),
    ("restart_experience_recall", "What did I tell you about the Marrowick cabinet before the restart?"),
    ("restart_follow_up", "What did I just ask you?"),
)


def scenario_phase(kind):
    return "restart_process" if kind in {k for k, _ in RESTART_SCENARIOS} else "initial_process"


def scenario_plan(turns, enabled, *, restart=False):
    if type(turns) is not int or turns < (len(SCENARIOS) if enabled else 1):
        raise ValueError("scenario workload needs at least six turns")
    if type(restart) is not bool or (restart and not enabled):
        raise ValueError("restart foreground requires scenario workload")
    plan = []
    for i in range(turns):
        marker = f"Mixed foreground turn {i:08d}."
        kind, prompt = SCENARIOS[i % len(SCENARIOS)] if enabled else ("generic", "")
        if restart and i == 1:
            prompt = "Today I repaired the copper latch on the Marrowick cabinet."
        plan.append((kind, f"{marker} {prompt}" if enabled else marker))
    if restart:
        plan.extend((kind, f"Mixed restart turn {i:08d}. {prompt}")
                    for i, (kind, prompt) in enumerate(RESTART_SCENARIOS))
    return plan


def historical_sources(rows, ids):
    sources = {}
    for slot, pair in HISTORICAL.items():
        matches = [event for event in ids if tuple(rows[event][-2:]) == pair]
        if len(matches) != 1:
            raise ValueError("scenario historical source identity differs")
        sources[slot] = {"event": matches[0], "user": pair[0], "reply": pair[1]}
    return sources


def restart_source(rows, prior_turn, reply):
    matches = [event for event, row in rows.items()
               if tuple(row[-2:]) == (prior_turn, reply)]
    if len(matches) != 1:
        raise ValueError("pre-restart experience identity differs")
    return {"event": matches[0], "user": prior_turn, "reply": reply}


def scenario_source_slots(kind):
    if kind == "ambiguous_recall":
        return (0, 1)
    if kind == "restart_experience_recall":
        return (2,)
    if kind in ("archive_recall", "restart_archive_recall"):
        return (0,)
    return ()


def scenario_receipt(messages, plan, index, sources, reply):
    kind, marker = plan[index]
    dialogue = [(m["role"], m["content"]) for m in messages if m["role"] != "system"]
    system = [m["content"] for m in messages if m["role"] == "system"]
    checks = {"current_user": bool(dialogue) and dialogue[-1] == ("user", marker)}
    evidence = []
    if kind in ("follow_up", "restart_follow_up"):
        checks["previous_exact_turn"] = dialogue[-3:] == [
            ("user", plan[index - 1][1]), ("assistant", reply), ("user", marker)]
    for slot in scenario_source_slots(kind):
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


def scenario_coverage(requests, turns, *, restart=False):
    plan = scenario_plan(turns, True, restart=restart)
    if len(requests) != len(plan):
        return False
    return all(r.get("marker") == marker and r.get("scenario", {}).get("kind") == kind
               and r.get("phase", "initial_process") == scenario_phase(kind)
               and r["scenario"].get("passed") is True
               for r, (kind, marker) in zip(requests, plan))
