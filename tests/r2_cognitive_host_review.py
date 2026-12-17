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
DEFER = "Defer this root until a second ordered review."
RETRY = "Reconsider the full inventory and prior dispositions."
DEFER_ORDINAL = 17


def _ordinary_choice(payload, candidate, native_base):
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


def review_choice(payload, candidate, native_base, *, defer=False):
    """The retry scenario is an explicit model decision, never a SQL advance."""
    if not defer:
        return _ordinary_choice(payload, candidate, native_base)
    try:
        data = json.loads(payload)
        stage = data["extended_semantic_review"]
        done, visited, deferred, review_pass = (
            stage[k] for k in ("explicitly_assessed", "visited_roots", "deferred_roots", "review_pass"))
    except (TypeError, ValueError, KeyError):
        return None
    if (type(data.get("candidate")) is not int or data["candidate"] != candidate or
            stage.get("distinct_native_roots") != ROOTS or stage.get("unresolved_roots") != 0 or
            any(type(n) is not int for n in (done, visited, deferred, review_pass)) or
            not 0 <= visited <= ROOTS or not 0 <= done <= ROOTS):
        return None
    if review_pass == 1:
        if deferred != int(visited >= DEFER_ORDINAL) or done != visited - deferred:
            return None
        if visited == ROOTS:
            if stage.get("retry_available") is not True or "adoption_seal" in stage:
                return None
            return json.dumps({"wait": False, "note": RETRY, "classification": None,
                               "extended_retry": True})
    elif review_pass == 2:
        if deferred != 0 or visited != done or stage.get("retry_available") is not False:
            return None
        if visited < ROOTS:
            prior = stage.get("prior_disposition")
            if not isinstance(prior, dict):
                return None
            wanted = ("defer", DEFER) if visited+1 == DEFER_ORDINAL else ("support", ASSESS)
            if ((prior.get("kind"), prior.get("note")) != wanted or
                    type(prior.get("reasoning_receipt")) is not int or prior["reasoning_receipt"] <= 0 or
                    type(prior.get("source_revision")) is not int or prior["source_revision"] <= 0):
                return None
    else:
        return None
    # Validate the same exact supplied root/page/seal as an ordinary pass.
    # Normalize only the counters; preserve native event, revision, text and slot.
    normalized = dict(stage, review_pass=1, deferred_roots=0, explicitly_assessed=visited)
    data["extended_semantic_review"] = normalized
    answer = _ordinary_choice(json.dumps(data), candidate, native_base)
    if answer is None:
        return None
    if review_pass == 1 and visited+1 == DEFER_ORDINAL:
        choice = json.loads(answer)
        choice["note"] = DEFER
        choice["extended_review"].update(kind="defer", note=DEFER)
        return json.dumps(choice)
    return answer


def verified_choices(records, candidate, native_base, *, defer):
    for record in records:
        if record.get("stage") != "concept_reasoning" or record.get("response") is None:
            continue
        payload = record["request"]["messages"][-1]["content"]
        expected = review_choice(payload, candidate, native_base, defer=defer)
        if expected is None:
            continue
        try:
            answer = json.loads(record["response"]["message"]["content"])
        except (TypeError, ValueError):
            continue
        if answer == json.loads(expected):
            request = json.loads(payload)
            yield record, request, request["extended_semantic_review"], answer



def review_pass_timing(records, candidate, native_base, *, defer=False):
    """Measure each exact fixture pass from the original observed offers.

    The durable assessment/retry/synthesis/adoption receipts are checked
    separately by verify_review. These intervals start at the first root
    offer, not the unobserved creation of the session. The final assessment
    commits between its offer and the first fully visited offer; neither
    the HTTP response nor this interval is itself a commit timestamp.
    One ModelObservation clock spans both process phases.
    """
    passes = (1, 2) if defer else (1,)
    roots = {n: {} for n in passes}
    finished = {n: [] for n in passes}
    synthesis, adoption = [], []
    final_pass = passes[-1]
    previous = -1
    for record, request, stage, answer in verified_choices(records, candidate, native_base, defer=defer):
        stamp = record.get("request_elapsed_ns")
        if type(stamp) is not int or stamp < previous or stamp < 0:
            raise ValueError("invalid review offer chronology")
        previous = stamp
        n = stage["review_pass"]
        if "extended_review" in answer:
            roots[n].setdefault(stage["visited_roots"], stamp)
        elif answer.get("extended_retry") is True:
            finished[n].append(stamp)
        elif "extended_synthesis" in answer and stage["integrated_rationales"] == 0:
            finished[n].append(stamp)
            synthesis.append(stamp)
        elif "knowledge" in answer:
            adoption.append(stamp)
    rows = []
    previous_end = -1
    for n in passes:
        if set(roots[n]) != set(range(ROOTS)) or not finished[n]:
            raise ValueError("incomplete review pass offer inventory")
        stamps = [roots[n][i] for i in range(ROOTS)]
        end = min(finished[n])
        if stamps != sorted(stamps) or not previous_end <= stamps[0] <= stamps[-1] <= end:
            raise ValueError("review pass offer order differs")
        rows.append({"review_pass": n, "root_offers": ROOTS,
                     "first_root_offer_ns": stamps[0], "last_root_offer_ns": stamps[-1],
                     "first_complete_offer_ns": end,
                     "first_offer_to_completion_lower_ns": stamps[-1]-stamps[0],
                     "first_offer_to_completion_upper_ns": end-stamps[0]})
        previous_end = end
    if not synthesis or not adoption or min(synthesis) != rows[-1]["first_complete_offer_ns"] or min(adoption) < min(synthesis):
        raise ValueError("complete synthesis/adoption offer timing missing")
    return {"scope": "verified fixture offers on one trial clock; completion visibility bounds, not commit timestamps",
            "passes": rows, "final_review_pass": final_pass,
            "first_synthesis_offer_ns": min(synthesis), "first_adoption_offer_ns": min(adoption),
            "synthesis_to_adoption_offer_ns": min(adoption)-min(synthesis)}


def deferred_restart_choice(payload, candidate, native_base, *, before_restart):
    answer = review_choice(payload, candidate, native_base, defer=True)
    if answer is None or not before_restart:
        return answer
    stage = json.loads(payload)["extended_semantic_review"]
    if stage["review_pass"] != 1 or stage["visited_roots"] >= DEFER_ORDINAL:
        # Deliberately invalid decision: hold the durable cut, not a
        # synthetic wait checkpoint, retry, or SQL-created progress.
        return "{}"
    return answer


def deferred_restart_snapshot(db, thread, candidate, native_base, generation):
    """Exact persisted first-pass cut, sampled outside timed foreground.

    None means the requested deferral has not yet committed. Once it has,
    do not allow an extra accepted assessment or retry to pass unnoticed.
    Caller owns the read snapshot; all rows come from the workspace.
    """
    rows = db.execute(
        "SELECT d.version,d.receipt,d.native_id,d.revision,d.slot,d.generation,d.digest,d.review,d.fence,"
        "d.note,r.note,r.wait,r.version,z.seal,s.generation,s.native_id,s.revision,s.digest "
        "FROM ci_extended_deferred_v1 d JOIN ci_concept_reasoning r ON r.id=d.receipt AND r.thread=d.thread "
        "JOIN ci_concept_reasoning_source s ON s.receipt=d.receipt AND s.slot=d.slot "
        "JOIN ci_extended_deferral_seal_v1 z ON z.receipt=d.receipt WHERE d.thread=?", (thread,)).fetchall()
    if not rows:
        if db.execute("SELECT count(*) FROM ci_extended_deferred_v1 WHERE thread=?", (thread,)).fetchone() != (0,):
            raise ValueError("deferral attribution or seal missing")
        return None
    assert len(rows) == 1
    version, rid, event, rev, slot, gen, digest, review, fence, note, reason, wait, rv, seal, sg, se, sr, sd = rows[0]
    assert event == native_base+DEFER_ORDINAL and gen == generation
    assert version > fence >= 0 and rid > 0 and rev > 0 and 1 <= slot <= 3
    assert (note, reason, wait, rv, sg, se, sr, sd) == (DEFER, DEFER, 0, version, gen, event, rev, digest)
    assert all(type(v) is bytes and len(v) == 32 for v in (digest, review, seal))
    assert db.execute("SELECT version FROM ci_thread WHERE id=?", (thread,)).fetchall() == [(version,)]
    assert db.execute("SELECT candidate,digest FROM ci_concept_checkpoint WHERE thread=? AND version=?",
                      (thread,version)).fetchall() == [(candidate,review)]
    sessions = db.execute("SELECT start_version,total,candidate FROM ci_extended_session WHERE thread=?",
                          (thread,)).fetchall()
    assert len(sessions) == 1
    start, total, owner = sessions[0]
    assert fence < start < version and (total,owner) == (ROOTS,candidate)
    assessed = db.execute(
        "SELECT a.ordinal,a.native_id,a.revision,a.receipt,a.slot,a.version,a.digest,a.generation,a.kind,a.note,"
        "r.version,r.wait,r.note,s.generation,s.native_id,s.revision,s.digest "
        "FROM ci_extended_assessment a JOIN ci_concept_reasoning r ON r.id=a.receipt AND r.thread=a.thread "
        "JOIN ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
        "WHERE a.thread=? AND a.start_version=? ORDER BY a.ordinal", (thread,start)).fetchall()
    assert len(assessed) == DEFER_ORDINAL-1
    assert db.execute("SELECT count(*) FROM ci_extended_assessment WHERE thread=?", (thread,)).fetchone() == (len(assessed),)
    prefix = []
    for ordinal, a in enumerate(assessed, 1):
        n, e, rev0, receipt, source_slot, v, dg, g, kind, rationale, rver, waiting, rnote, sgen, sevent, srev, sdigest = a
        assert (n,e,g,kind,rationale,rver,waiting,rnote,sgen,sevent,srev,sdigest) == (
            ordinal,native_base+ordinal,generation,1,ASSESS,v,0,"Read this root.",g,e,rev0,dg)
        assert start <= v < version and 0 < receipt < rid and rev0 > 0 and 1 <= source_slot <= 3
        assert type(dg) is bytes and len(dg) == 32
        prefix.append([n,e,rev0,receipt,source_slot,v,dg.hex()])
    assert len({a[3] for a in prefix}) == len(prefix)
    for table in ("ci_extended_gap","ci_extended_retry_v1","ci_extended_synthesis"):
        assert db.execute("SELECT count(*) FROM "+table+" WHERE thread=?", (thread,)).fetchone() == (0,)
    assert db.execute("SELECT count(*) FROM ci_extended_decision_v1 d JOIN ci_concept_reasoning r ON r.id=d.receipt "
                      "WHERE r.thread=?", (thread,)).fetchone() == (0,)
    return {"thread":thread,"candidate":candidate,"generation":generation.hex(),
            "session_start":start,"checkpoint_version":version,"fence":fence,"review":review.hex(),
            "event":event,"revision":rev,"receipt":rid,"slot":slot,"digest":digest.hex(),"seal":seal.hex(),
            "assessed_prefix":prefix}


def verify_deferred_restart(records, candidate, native_base, before, reopened, final):
    """Bind the stopped-store cut to actual offers on both processes."""
    assert before is not None and before == reopened
    assert (before["event"],before["revision"],before["receipt"]) == (
        final["deferred_event"],final["deferred_revision"],final["deferral_receipt"])
    initial, restarted = [], []
    for record, request, stage, answer in verified_choices(records, candidate, native_base, defer=True):
        if "extended_review" not in answer:
            continue
        choice = answer["extended_review"]
        row = next(r for r in request["utterances"] if r["slot"] == choice["slot"])
        stamp = record["request_elapsed_ns"]
        assert type(stamp) is int and stamp >= 0
        if record["phase"] == "initial_process":
            assert stage["review_pass"] == 1 and stage["visited_roots"] < DEFER_ORDINAL
            if choice["kind"] == "defer":
                assert (row["native_event"],row["source_revision"],choice["slot"]) == (
                    before["event"],before["revision"],before["slot"])
                initial.append(stamp)
        elif record["phase"] == "restart_process":
            assert not (stage["review_pass"] == 1 and stage["visited_roots"] < DEFER_ORDINAL)
            restarted.append((stamp,stage,row))
    assert initial and restarted
    stamp,stage,row = min(restarted,key=lambda x:x[0])
    assert max(initial) <= stamp and (stage["review_pass"],stage["visited_roots"],
        stage["explicitly_assessed"],stage["deferred_roots"],row["native_event"]) == (
            1,DEFER_ORDINAL,DEFER_ORDINAL-1,1,native_base+DEFER_ORDINAL+1)
    return {"before_stop":before,"reopened":reopened,
            "next_native_event":row["native_event"],"next_revision":row["source_revision"],
            "deferral_offer_to_restart_offer_ms":(stamp-max(initial))/1e6,
            "scope":"durable deferral and exact prefix across ordinary process restart; observed HTTP offers"}


def verify_retry(db, records, thread, candidate, native_base, generation):
    """Reconcile both durable passes, explicit retry and prior-disposition transport."""
    ((version, receipt, prior_start, prior_done, prior_deferred, note, wait),) = db.execute(
        "SELECT t.version,t.receipt,t.prior_start,t.prior_done,t.prior_deferred,r.note,r.wait "
        "FROM ci_extended_retry_v1 t JOIN ci_concept_reasoning r ON r.id=t.receipt "
        "WHERE t.thread=? AND r.thread=t.thread AND r.version=t.version", (thread,)).fetchall()
    assert prior_done == ROOTS-1 and prior_deferred == 1 and (note, wait) == (RETRY, 0)
    ((event, revision, deferral, slot, gen, dnote, rnote, dwait, same, seal),) = db.execute(
        "SELECT d.native_id,d.revision,d.receipt,d.slot,d.generation,d.note,r.note,r.wait,"
        "s.generation=d.generation AND s.native_id=d.native_id AND s.revision=d.revision AND s.digest=d.digest,z.seal "
        "FROM ci_extended_deferred_v1 d JOIN ci_concept_reasoning r ON r.id=d.receipt AND r.thread=d.thread "
        "JOIN ci_concept_reasoning_source s ON s.receipt=d.receipt AND s.slot=d.slot "
        "JOIN ci_extended_deferral_seal_v1 z ON z.receipt=d.receipt "
        "WHERE d.thread=? AND r.version=d.version AND EXISTS (SELECT 1 FROM ci_extended_retry_v1 t "
        "WHERE t.thread=d.thread AND t.review=d.review AND t.basis_fence=d.fence AND d.version<t.version)",
        (thread,)).fetchall()
    assert (event, gen, dnote, rnote, dwait, same) == (
        native_base+DEFER_ORDINAL, generation, DEFER, DEFER, 0, 1)
    assert 1 <= slot <= 3 and revision > 0 and 0 < deferral < receipt
    assert isinstance(seal, bytes) and len(seal) == 32
    before = db.execute(
        "SELECT a.ordinal,a.native_id,a.revision,a.receipt,a.slot,a.generation,a.kind,a.note,"
        "r.note,r.wait,s.generation=a.generation AND s.native_id=a.native_id AND s.revision=a.revision AND s.digest=a.digest "
        "FROM ci_extended_assessment a JOIN ci_concept_reasoning r ON r.id=a.receipt AND r.thread=a.thread "
        "JOIN ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
        "WHERE a.thread=? AND a.start_version=? AND r.version=a.version AND a.version<? ORDER BY a.ordinal",
        (thread, prior_start, version)).fetchall()
    expected_events = [native_base+n for n in range(1, ROOTS+1) if n != DEFER_ORDINAL]
    assert len(before) == len(expected_events) and [r[1] for r in before] == expected_events
    prior = {event: (revision, deferral, "defer", DEFER)}
    first_expected = {(event, revision, slot, "defer")}
    for ordinal, row in enumerate(before, 1):
        n, native, rev, rid, source_slot, g, kind, rationale, reason, waiting, same = row
        assert (n, g, kind, rationale, reason, waiting, same) == (
            ordinal, generation, 1, ASSESS, "Read this root.", 0, 1)
        assert rev > 0 and 0 < rid < receipt and 1 <= source_slot <= 3
        prior[native] = (rev, rid, "support", ASSESS)
        first_expected.add((native, rev, source_slot, "support"))
    assert len({value[1] for value in prior.values()}) == ROOTS
    sessions = db.execute(
        "SELECT start_version,total,candidate FROM ci_extended_session WHERE thread=? ORDER BY start_version",
        (thread,)).fetchall()
    assert sessions == [(prior_start, ROOTS, candidate), (version+1, ROOTS, candidate)]
    assert db.execute("SELECT count(*) FROM ci_extended_gap WHERE thread=?", (thread,)).fetchone() == (0,)
    assert db.execute("SELECT count(*) FROM ci_extended_assessment WHERE thread=?", (thread,)).fetchone() == (2*ROOTS-1,)
    assert db.execute("SELECT count(*) FROM ci_extended_synthesis WHERE thread=?", (thread,)).fetchone() == (PAGES,)
    assert db.execute("SELECT count(*) FROM ci_extended_assessment WHERE thread=? AND start_version=? AND receipt<=?",
                      (thread, version+1, receipt)).fetchone() == (0,)
    seen_first, seen_second = set(), set()
    deferred_offer, deferred_visible, retry_offer, revisit, final_offer = [], [], [], [], []
    first_offer = []
    for record, request, stage, answer in verified_choices(records, candidate, native_base, defer=True):
        stamp = record.get("request_elapsed_ns")
        assert type(stamp) is int and stamp >= 0
        if stage["review_pass"] == 1:
            first_offer.append(stamp)
            if stage["deferred_roots"] == 1:
                deferred_visible.append(stamp)
            if answer.get("extended_retry") is True:
                retry_offer.append(stamp)
                continue
            choice = answer["extended_review"]
            row = next(r for r in request["utterances"] if r["slot"] == choice["slot"])
            seen_first.add((row["native_event"], row["source_revision"], choice["slot"], choice["kind"]))
            if choice["kind"] == "defer":
                deferred_offer.append(stamp)
        elif "extended_review" in answer:
            choice = answer["extended_review"]
            row = next(r for r in request["utterances"] if r["slot"] == choice["slot"])
            old = stage["prior_disposition"]
            native = row["native_event"]
            rev, rid, kind, rationale = prior[native]
            assert (old["source_revision"], old["reasoning_receipt"], old["kind"], old["note"]) == (
                rev, rid, kind, rationale)
            assert row["source_revision"] == rev
            seen_second.add(native)
            if native == event:
                revisit.append(stamp)
        elif "knowledge" in answer:
            final_offer.append(stamp)
    assert first_expected <= seen_first and seen_second == set(prior)
    assert all((first_offer, deferred_offer, deferred_visible, retry_offer, revisit, final_offer))
    first, offered, visible, retry, revisited, complete = (
        min(first_offer), min(deferred_offer), min(deferred_visible),
        min(retry_offer), min(revisit), min(final_offer))
    assert first <= offered <= visible <= retry <= revisited <= complete
    return {"first_pass_assessments": ROOTS-1, "first_pass_deferrals": 1,
            "retry_receipt": receipt, "retry_version": version, "deferred_event": event,
            "deferred_revision": revision, "deferral_receipt": deferral,
            "prior_dispositions_revisited": len(seen_second),
            "timing": {"scope": "observed model offer times; durable deferral between initial offer and later deferred-count offer",
                       "deferred_revisit_lower_ms": (revisited-visible)/1e6,
                       "deferred_revisit_upper_ms": (revisited-offered)/1e6,
                       "first_to_adoption_offer_ms": (complete-first)/1e6,
                       "retry_offer_to_revisit_ms": (revisited-retry)/1e6}}


def verify_review(db, records, thread, candidate, native_base, generation, *, defer=False):
    """Require persisted source/receipt rows and their observed HTTP choices."""
    retry = verify_retry(db, records, thread, candidate, native_base, generation) if defer else None
    assessment_filter = " AND a.start_version=?" if defer else ""
    synthesis_filter = " AND y.start_version=?" if defer else ""
    params = (thread, retry["retry_version"]+1) if defer else (thread,)
    assessments = db.execute(
        "SELECT a.ordinal,a.native_id,a.revision,a.receipt,a.slot,a.generation,a.kind,a.note,"
        "r.wait,r.note,s.generation,s.native_id,s.revision,s.digest=a.digest "
        "FROM ci_extended_assessment a JOIN ci_concept_reasoning r ON r.id=a.receipt "
        "JOIN ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
        "WHERE a.thread=?" + assessment_filter + " ORDER BY a.ordinal", params).fetchall()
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
        "WHERE y.thread=?" + synthesis_filter + " ORDER BY y.from_count", params).fetchall()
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
    if defer:
        assert min(row[3] for row in assessments) > retry["retry_receipt"]
        assert max(row[3] for row in assessments) < min(row[2] for row in synthesis)
        assert max(row[2] for row in synthesis) < receipt
    seen_assess, seen_synth, seen_seals = set(), set(), set()
    for record, request, stage, answer in verified_choices(records, candidate, native_base, defer=defer):
        if defer and stage["review_pass"] != 2:
            continue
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
            "candidate": candidate, "adoption_receipt": receipt, "adoption_seal": seal.hex(),
            "pass_timing": review_pass_timing(records, candidate, native_base, defer=defer),
            **({"retry": retry} if defer else {})}
