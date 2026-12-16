"""Scripted original-host review choices, bound to the serialized offer.

Never advance an assessment or adoption through SQL. The native host
must accept the actual model response and persist the corresponding
receipt. A response is not evidence of acceptance on its own.
"""
import json

ROOTS = 53
PAGES = 27
ASSESS = "The original reported preference supports this scope."
SYNTH = "A revisable scoped pattern across the supplied preferences."
ADOPT = "Accept the scoped pattern as revisable."


def review_choice(payload, candidate, native_base):
    try:
        data = json.loads(payload)
    except (TypeError, ValueError):
        return None
    if not isinstance(data, dict) or type(data.get("candidate")) is not int or data["candidate"] != candidate:
        return None
    stage = data.get("extended_semantic_review")
    if not isinstance(stage, dict) or stage.get("distinct_native_roots") != ROOTS:
        return None
    if stage.get("unresolved_roots") != 0 or stage.get("deferred_roots") != 0 or stage.get("review_pass") != 1:
        return None
    done = stage.get("explicitly_assessed")
    if type(done) is not int or not 0 <= done <= ROOTS or stage.get("visited_roots") != done:
        return None
    if done < ROOTS:
        event = native_base + done + 1
        slot = stage.get("assessment_slot")
        if (stage.get("target_available") is not True or stage.get("next_native_event") != event or
                type(slot) is not int or not 1 <= slot <= 3):
            return None
        rows = data.get("utterances")
        if not isinstance(rows, list):
            return None
        matches = [row for row in rows if isinstance(row, dict) and row.get("slot") == slot and
                   row.get("native_event") == event and row.get("user_text") == f"reported preference {done+1}" and
                   type(row.get("source_revision")) is int and row["source_revision"] > 0]
        if len(matches) != 1:
            return None
        choice = {"wait": False, "note": "Read this root.", "classification": None,
                  "extended_review": {"slot": slot, "kind": "support", "note": ASSESS}}
    else:
        first = stage.get("integrated_rationales")
        page = stage.get("next_rationales")
        if type(first) is not int or not 0 <= first <= ROOTS or not isinstance(page, list):
            return None
        if first < ROOTS:
            if first % 2 or stage.get("synthesis_complete") is not False or len(page) != min(2, ROOTS-first):
                return None
            for n, row in enumerate(page, first+1):
                if (not isinstance(row, dict) or row.get("native_event") != native_base+n or
                        row.get("kind") != "support" or row.get("prior_interpretation") != ASSESS or
                        type(row.get("source_revision")) is not int or row["source_revision"] <= 0 or
                        type(row.get("reasoning_receipt")) is not int or row["reasoning_receipt"] <= 0):
                    return None
            choice = {"wait": False, "note": "Integrate this page.", "classification": None,
                      "extended_synthesis": {"note": SYNTH}}
        else:
            seal = stage.get("adoption_seal")
            if (stage.get("synthesis_complete") is not True or page or
                    stage.get("previous_synthesis") != SYNTH or type(seal) is not str or
                    len(seal) != 64 or any(c not in "0123456789abcdef" for c in seal)):
                return None
            choice = {"wait": True, "note": ADOPT, "classification": None,
                      "knowledge": {"kind": "adopt_extended", "seal": seal}}
    return json.dumps(choice)


def verify_review(db, records, thread, candidate, native_base, generation):
    """Require persisted source/receipt rows and their observed HTTP choices."""
    assessments = db.execute(
        "SELECT a.ordinal,a.native_id,a.revision,a.receipt,a.slot,a.generation,a.kind,a.note,"
        "r.wait,r.note,s.generation,s.native_id,s.revision,s.digest=a.digest "
        "FROM ci_extended_assessment a JOIN ci_concept_reasoning r ON r.id=a.receipt "
        "JOIN ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
        "WHERE a.thread=? ORDER BY a.ordinal", (thread,)).fetchall()
    assert len(assessments) == ROOTS
    for ordinal, row in enumerate(assessments, 1):
        n, event, revision, receipt, slot, gen, kind, note, wait, reason, sgen, sevent, srev, same = row
        assert (n, event, gen, kind, note, wait, reason) == (
            ordinal, native_base+ordinal, generation, 1, ASSESS, 0, "Read this root.")
        assert revision > 0 and receipt > 0 and 1 <= slot <= 3
        assert (sgen, sevent, srev, same) == (gen, event, revision, 1)
    assert len({row[3] for row in assessments}) == ROOTS
    synthesis = db.execute(
        "SELECT y.from_count,y.through_count,y.receipt,y.note,r.wait,r.note "
        "FROM ci_extended_synthesis y JOIN ci_concept_reasoning r ON r.id=y.receipt "
        "WHERE y.thread=? ORDER BY y.from_count", (thread,)).fetchall()
    assert len(synthesis) == PAGES
    for page, row in enumerate(synthesis):
        first, through, receipt, note, wait, reason = row
        assert (first, through, note, wait, reason) == (
            page*2, min(page*2+2, ROOTS), SYNTH, 0, "Integrate this page.")
        assert receipt > 0
    ((receipt, seal, state, decision_note, reason, wait, owner_thread),) = db.execute(
        "SELECT d.receipt,d.seal,d.state,d.note,r.note,r.wait,r.thread "
        "FROM ci_extended_decision_v1 d JOIN ci_concept_reasoning r ON r.id=d.receipt").fetchall()
    assert state == 2 and owner_thread == thread and decision_note == reason == ADOPT and wait == 1
    assert type(seal) is bytes and len(seal) == 32
    assert len({*(row[3] for row in assessments), *(row[2] for row in synthesis), receipt}) == ROOTS+PAGES+1
    seen_assess, seen_synth, seen_seals = set(), set(), set()
    for record in records:
        if record.get("stage") != "concept_reasoning" or record.get("response") is None:
            continue
        payload = record["request"]["messages"][-1]["content"]
        expected = review_choice(payload, candidate, native_base)
        if expected is None:
            continue
        try:
            answer = json.loads(record["response"]["message"]["content"])
        except (TypeError, ValueError):
            continue
        if answer != json.loads(expected):
            continue
        request = json.loads(payload)
        stage = request["extended_semantic_review"]
        if "extended_review" in answer:
            slot = answer["extended_review"]["slot"]
            row = next(r for r in request["utterances"] if r.get("slot") == slot)
            seen_assess.add((row["native_event"], row["source_revision"], slot))
        elif "extended_synthesis" in answer:
            seen_synth.add((stage["integrated_rationales"],
                            tuple((r["native_event"], r["source_revision"], r["reasoning_receipt"])
                                  for r in stage["next_rationales"])))
        else:
            seen_seals.add(answer["knowledge"]["seal"])
    assert {(a[1], a[2], a[4]) for a in assessments} <= seen_assess
    assert {(first, tuple((a[1], a[2], a[3]) for a in assessments[first:through]))
            for first, through, *_ in synthesis} <= seen_synth
    assert seal.hex() in seen_seals
    return {"assessments": ROOTS, "synthesis_pages": PAGES,
            "roots": [[a[1], a[2]] for a in assessments],
            "synthesis_ranges": [[r[0], r[1]] for r in synthesis],
            "candidate": candidate, "adoption_receipt": receipt, "adoption_seal": seal.hex()}
