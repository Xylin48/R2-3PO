"""V40 stopped-owner measurements of semantic and reconciliation backlog.

These are private fixture observations, not scheduler operations. Count
actual rows, never subtract sparse IDs as if they were counts. Persisted
catalog and review bases can be stale; do not turn them into current
native validity or a semantic decision. The caller samples only stopped
process boundaries, outside foreground, cache and drain timing windows.
"""
from contextlib import closing, ExitStack
import hashlib
import json
import math
import sqlite3
import time

SCOPE = "stopped derived-owner snapshots; stored boundaries, not fresh native validity or live fairness"
STAGES = ("initial", "restart", "final")


def one(db, sql, args=()):
    rows = db.execute(sql, args).fetchall()
    if len(rows) != 1:
        raise ValueError("semantic observation singleton differs")
    return rows[0]


def scalar(db, sql, args=()):
    return one(db, sql, args)[0]


def nonnegative(n):
    return type(n) is int and n >= 0


def stamp(n):
    if not nonnegative(n):
        raise ValueError("invalid semantic counter")
    return n


def hex_blob(value, size):
    if type(value) is not bytes or len(value) != size:
        raise ValueError("invalid semantic identity")
    return value.hex()


def optional_row(db, sql, args=()):
    rows = db.execute(sql, args).fetchall()
    if len(rows) > 1:
        raise ValueError("duplicate semantic observation identity")
    return rows[0] if rows else None


def index_snapshot(db):
    serial = stamp(scalar(db, "SELECT serial FROM ci_history_epoch WHERE id=1"))
    barrier = stamp(scalar(db, "SELECT serial FROM ci_history_epoch_barrier WHERE id=1"))
    if not 0 < barrier <= serial:
        raise ValueError("invalid semantic epoch boundary")
    boot_queue, boot_offer, boot_done, after, through = one(db,
        "SELECT boot_queue,boot_offer,boot_done,candidate_after,candidate_through "
        "FROM ci_cue_reconcile_state WHERE singleton=1")
    for v in (boot_offer, after, through):
        stamp(v)
    if boot_done not in (0, 1):
        raise ValueError("invalid cue bootstrap state")
    unmaterialized = stamp(scalar(db,
        "SELECT count(*) FROM ci_formation_result f WHERE NOT EXISTS "
        "(SELECT 1 FROM ci_cue_event e WHERE e.queue=f.queue AND e.offer=f.offer)"))
    event_head = stamp(scalar(db, "SELECT coalesce(max(id),0) FROM ci_cue_event"))
    candidates = {}
    for row in db.execute(
        "SELECT c.id,a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id,c.predicate,c.scope,"
        "coalesce(h.serial,0),coalesce(e.serial,0),coalesce(m.serial,0),coalesce(q.after_event,0) "
        "FROM ci_candidate c LEFT JOIN ci_ref a ON a.id=c.subject LEFT JOIN ci_ref b ON b.id=c.object "
        "LEFT JOIN ci_history_candidate_epoch h ON h.candidate=c.id "
        "LEFT JOIN ci_inventory_extra_epoch e ON e.candidate=c.id "
        "LEFT JOIN ci_inventory_membership_epoch m ON m.candidate=c.id "
        "LEFT JOIN ci_cue_reconcile_candidate q ON q.candidate=c.id ORDER BY c.id"):
        cid, ag, ao, aid, bg, bo, bid, predicate, scope, hist, extra, membership, cursor = row
        for v in (cid, ao, aid, bo, bid, hist, extra, membership, cursor):
            stamp(v)
        if not cid or not aid or not bid or max(hist, extra, membership) > serial or cursor > event_head:
            raise ValueError("invalid candidate-local observation boundary")
        identity = hashlib.sha256(json.dumps(
            [hex_blob(ag,16), ao, aid, hex_blob(bg,16), bo, bid, predicate, scope],
            ensure_ascii=True, separators=(",", ":")).encode("ascii")).hexdigest()
        count, classification_head = one(db, "SELECT count(*),coalesce(max(id),0) FROM ci_candidate_evidence WHERE candidate=?", (cid,))
        cue_count, cue_head = one(db, "SELECT count(*),coalesce(max(id),0) FROM ci_candidate_cue WHERE candidate=?", (cid,))
        # Exact two directed anchor ranges from r2_ci_cue_events_tx;
        # UNION deduplicates a reflexive endpoint. Other-owner legacy
        # endpoints are not a supported current reconciliation basis.
        pending = None
        if ao == bo == 2:
            pending = stamp(scalar(db,
                "SELECT count(*) FROM (SELECT id FROM ci_cue_event WHERE generation=?1 AND prior_id=?2 "
                "AND NOT(generation=?3 AND turn_id=?4) AND id>?5 "
                "UNION SELECT id FROM ci_cue_event WHERE generation=?3 AND prior_id=?4 "
                "AND NOT(generation=?1 AND turn_id=?2) AND id>?5)",
                (ag,aid,bg,bid,cursor)))
        epoch = max(barrier,hist,extra)
        member_epoch = max(barrier,membership)
        catalog = optional_row(db,
            "SELECT epoch,classification_through,cue_through,classification_after,cue_after,classified,cues,"
            "sources,roots,complete,digest FROM ci_inventory_pass WHERE candidate=?", (cid,))
        stored_catalog = None
        if catalog is not None:
            ep,ct,qt,ca,qa,classified,cues,sources,roots,complete,digest = catalog
            for v in catalog[:-1]:
                stamp(v)
            if not (ep > 0 and classified <= ca <= ct and cues <= qa <= qt and
                    0 <= roots <= sources and sources >= 1 and complete in (0,1) and
                    (not qa or ca == ct) and (not complete or (ca == ct and qa == qt))):
                raise ValueError("invalid stored inventory progress")
            stored_catalog = {"epoch":ep,"classification_through":ct,"cue_through":qt,
                "classification_after":ca,"cue_after":qa,"classified":classified,"cues":cues,
                "dependencies":sources,"roots":roots,"complete":bool(complete),"digest":hex_blob(digest,32),
                "unvisited_classification_rows":stamp(scalar(db,
                    "SELECT count(*) FROM ci_candidate_evidence WHERE candidate=? AND id>? AND id<=?",(cid,ca,ct))),
                "unvisited_cue_rows":stamp(scalar(db,
                    "SELECT count(*) FROM ci_candidate_cue WHERE candidate=? AND id>? AND id<=?",(cid,qa,qt))),
                "observed_boundary_matches":bool(boot_done and pending == 0 and (count > 32 or cue_count > 8)
                    and ep == epoch and ct == classification_head and qt == cue_head)}
        native = optional_row(db,
            "SELECT pass,membership,catalog_epoch,classification_through,cue_through,total,visited,resolved,"
            "admissible,checked_epoch,checked,current,current_text,phase,catalog_digest "
            "FROM ci_inventory_native_pass WHERE candidate=?", (cid,))
        stored_native = None
        if native is not None:
            pid,me,ep,ct,qt,total,visited,resolved,admissible,ce,checked,current,current_text,phase,digest = native
            for v in native[:-1]:
                stamp(v)
            if not (pid > 0 and me > 0 and ep > 0 and total > 0 and
                    0 <= admissible <= resolved <= visited <= total and
                    0 <= current_text <= current <= min(checked,resolved) and current_text <= admissible and
                    checked <= total and phase in (1,2,3) and
                    ((phase == 1 and visited < total and ce == checked == 0) or
                     (phase == 2 and visited == total and ce >= ep and checked < total) or
                     (phase == 3 and visited == checked == total and ce >= ep))):
                raise ValueError("invalid stored native inventory progress")
            dg = hex_blob(digest,32)
            stored_native = {"pass":pid,"membership_epoch":me,"catalog_epoch":ep,
                "classification_through":ct,"cue_through":qt,"total":total,"visited":visited,
                "resolved":resolved,"admissible":admissible,"checked_epoch":ce,"checked":checked,
                "current":current,"current_text":current_text,"phase":phase,"catalog_digest":dg,
                "unvisited":total-visited,"unchecked":total-checked,"observed_unresolved":visited-resolved,
                "observed_inadmissible":resolved-admissible,
                # This is only a counter/basis check: the runtime
                # additionally checks exact owner tokens and rows.
                "observed_boundary_matches":bool(stored_catalog and stored_catalog["complete"] and
                    stored_catalog["observed_boundary_matches"] and phase == 3 and me == member_epoch and
                    ce == epoch and total == stored_catalog["dependencies"] and ct == classification_head and qt == cue_head)}
        candidates[str(cid)] = {"identity":identity,"history_stamp":hist,"inventory_stamp":extra,
            "membership_stamp":membership,"effective_epoch":epoch,"effective_membership_epoch":member_epoch,
            "classification_rows":stamp(count),"classification_head":stamp(classification_head),
            "cue_rows":stamp(cue_count),"cue_head":stamp(cue_head),"reconciliation_cursor":cursor,
            "pending_materialized_events":pending,"catalog":stored_catalog,"native_pass":stored_native}
    if len(candidates) != scalar(db,"SELECT count(*) FROM ci_candidate"):
        raise ValueError("candidate inventory differs")
    return {"global_serial":serial,"shared_barrier":barrier,"bootstrap_queue":hex_blob(boot_queue,16),
            "bootstrap_offer":boot_offer,"bootstrap_done":bool(boot_done),
            "bootstrap_missing_events":unmaterialized,"visit_after":after,"visit_through":through,
            "cue_event_head":event_head,"candidates":candidates}


def workspace_snapshot(db):
    threads = {}
    for thread, version, state, candidate, checkpoint, review in db.execute(
        "SELECT t.id,t.version,t.state,c.candidate,c.version,c.digest FROM ci_thread t "
        "LEFT JOIN ci_concept_checkpoint c ON c.thread=t.id AND c.version="
        "(SELECT max(v.version) FROM ci_concept_checkpoint v WHERE v.thread=t.id) ORDER BY t.id"):
        if not (type(thread) is int and thread > 0 and type(version) is int and version > 0 and state in (1,2,3,4,5)):
            raise ValueError("invalid observed thread")
        item = {"thread_version":version,"thread_state":state,"candidate":candidate,
                "checkpoint_version":checkpoint,"review":None,"persisted_pass":None}
        threads[str(thread)] = item
        if candidate is None:
            continue
        if not (type(candidate) is int and candidate > 0 and 0 < checkpoint <= version):
            raise ValueError("invalid concept checkpoint")
        item["review"] = hex_blob(review,32)
        basis = stamp(scalar(db,
            "SELECT coalesce(max(version),0) FROM ci_concept_checkpoint "
            "WHERE thread=? AND version<=? AND digest<>?", (thread,version,review)))
        retry = optional_row(db,
            "SELECT version,receipt FROM ci_extended_retry_v1 WHERE thread=? AND review=? AND basis_fence=? AND version<=?",
            (thread,review,basis,version))
        fence = retry[0] if retry else basis
        if not basis <= fence <= version:
            raise ValueError("invalid stored retry fence")
        session = optional_row(db,
            "SELECT start_version,candidate,epoch,total,review,inventory FROM ci_extended_session "
            "WHERE thread=? ORDER BY start_version DESC LIMIT 1", (thread,))
        active = session if session and session[0] > fence and session[1] == candidate and session[4] == review else None
        if session and session[0] > version:
            raise ValueError("future extended session")
        gaps = stamp(scalar(db,"SELECT count(*) FROM ci_extended_gap WHERE thread=? AND review=? AND fence=? AND version<=?",
                           (thread,review,fence,version)))
        deferred = stamp(scalar(db,"SELECT count(*) FROM ci_extended_deferred_v1 WHERE thread=? AND review=? AND fence=? AND version<=?",
                               (thread,review,fence,version)))
        # Gaps and deferrals can predate the first explicit assessment;
        # there is then no persisted session total. Never infer one from
        # a separately observed or potentially newer knowledge catalog.
        saved = {"basis_fence":basis,"pass_fence":fence,"review_pass":2 if retry else 1,
                 "retry_receipt":retry[1] if retry else None,"gaps":gaps,"deferred":deferred,
                 "session_start":None,"session_epoch":None,"inventory_digest":None,"total":None,
                 "assessed":0,"unvisited":None,"unassessed":None,"synthesis_pages":0,"synthesis_through":0}
        if active:
            start, _, ep, total, _, inventory = active
            assessed = stamp(scalar(db,"SELECT count(*) FROM ci_extended_assessment "
                "WHERE thread=? AND start_version=? AND version<=?",(thread,start,version)))
            pages, integrated = one(db,"SELECT count(*),coalesce(max(through_count),0) FROM ci_extended_synthesis "
                "WHERE thread=? AND start_version=? AND version<=?", (thread,start,version))
            if not (total > 0 and ep > 0 and assessed+gaps+deferred <= total and
                    nonnegative(pages) and 0 <= integrated <= assessed):
                raise ValueError("invalid stored semantic backlog")
            saved.update(session_start=start,session_epoch=ep,inventory_digest=hex_blob(inventory,32),
                         total=total,assessed=assessed,unvisited=total-assessed-gaps-deferred,
                         unassessed=total-assessed,synthesis_pages=pages,synthesis_through=integrated)
        item["persisted_pass"] = saved
    return threads


def snapshot(workspace, layout, physical, stage):
    """Caller has stopped the private process; same-file shares one read."""
    if stage not in STAGES or layout not in ("one-file","three-file","four-file"):
        raise ValueError("invalid stopped semantic observation placement")
    started = time.monotonic()
    with ExitStack() as stack:
        def opened(role):
            path = workspace / physical[role]
            db = stack.enter_context(closing(sqlite3.connect(path.resolve().as_uri()+"?mode=ro",uri=True,timeout=5)))
            db.execute("PRAGMA query_only=ON")
            db.execute("BEGIN")
            return db
        if layout == "one-file":
            work = index = opened("combined")
        else:
            work = opened("workspace")
            index = opened("knowledge" if layout == "four-file" else "index")
        result = {"stage":stage,"index":index_snapshot(index),"threads":workspace_snapshot(work)}
    result["observation_elapsed_ms"] = (time.monotonic()-started)*1000
    return result


def snapshot_summary(sample):
    i, threads = sample["index"], sample["threads"]
    candidates = list(i["candidates"].values())
    passes = [t["persisted_pass"] for t in threads.values() if t["thread_state"] < 4 and t["persisted_pass"] is not None]
    pending = [c["pending_materialized_events"] for c in candidates]
    catalog = [c["catalog"] for c in candidates if c["catalog"] is not None]
    native = [c["native_pass"] for c in candidates if c["native_pass"] is not None]
    known = [p for p in passes if p["total"] is not None]
    return {"candidates":len(candidates),"classification_rows":sum(c["classification_rows"] for c in candidates),
            "cue_rows":sum(c["cue_rows"] for c in candidates),
            "reconciliation_pending_materialized_events":sum(v for v in pending if v is not None),
            "reconciliation_unknown_candidates":sum(v is None for v in pending),
            "bootstrap_missing_events":i["bootstrap_missing_events"],
            "catalogs_with_matching_completed_boundary":sum(c["complete"] and c["observed_boundary_matches"] for c in catalog),
            "stored_catalog_dependencies":sum(c["dependencies"] for c in catalog),
            "stored_catalog_roots":sum(c["roots"] for c in catalog),
            "stored_native_unvisited":sum(v["unvisited"] for v in native),
            "stored_native_unchecked":sum(v["unchecked"] for v in native),
            "active_checkpoint_passes":len(passes),"active_passes_without_total":len(passes)-len(known),
            "stored_semantic_unvisited":sum(p["unvisited"] for p in known),
            "stored_semantic_unassessed":sum(p["unassessed"] for p in known),
            "stored_semantic_deferred":sum(p["deferred"] for p in passes),
            "stored_semantic_gaps":sum(p["gaps"] for p in passes)}


def epoch_delta(before, after):
    a,b = before["index"],after["index"]
    if b["global_serial"] < a["global_serial"] or b["shared_barrier"] < a["shared_barrier"]:
        raise ValueError("stopped epoch allocator regressed")
    old,new = a["candidates"],b["candidates"]
    common = [k for k in old.keys() & new.keys() if old[k]["identity"] == new[k]["identity"]]
    changes = {"same_identity_candidates":len(common),
               "new_candidates":len(new)-len(common),"removed_candidates":len(old)-len(common),
               "global_serial_delta":b["global_serial"]-a["global_serial"],
               "shared_barrier_delta":b["shared_barrier"]-a["shared_barrier"]}
    for field in ("history_stamp","inventory_stamp","membership_stamp","effective_epoch","effective_membership_epoch"):
        if any(new[k][field] < old[k][field] for k in common):
            raise ValueError("candidate-local epoch regressed")
        changes[field+"_changed_candidates"] = sum(new[k][field] != old[k][field] for k in common)
    return changes


def report(layout, samples):
    labels = [s["stage"] for s in samples]
    if labels not in (["initial","final"],["initial","restart","final"]):
        raise ValueError("stopped semantic snapshot inventory differs")
    return {"scope":SCOPE,"layout":layout,"samples":samples,
            "initial":snapshot_summary(samples[0]),"final":snapshot_summary(samples[-1]),
            "epoch_intervals":[{"from":a["stage"],"to":b["stage"],**epoch_delta(a,b)}
                               for a,b in zip(samples,samples[1:])],
            "epoch_total":epoch_delta(samples[0],samples[-1])}


def valid_report(value, layout, restart):
    try:
        if (type(value) is not dict or value["scope"] != SCOPE or value["layout"] != layout or
                [s["stage"] for s in value["samples"]] != (["initial","restart","final"] if restart else ["initial","final"])):
            return False
        for sample in value["samples"]:
            elapsed = sample["observation_elapsed_ms"]
            if type(elapsed) not in (float,int) or not math.isfinite(elapsed) or elapsed < 0:
                return False
            i = sample["index"]
            if not 0 < i["shared_barrier"] <= i["global_serial"]:
                return False
            for c in i["candidates"].values():
                if (not all(nonnegative(c[k]) for k in ("history_stamp","inventory_stamp","membership_stamp",
                        "classification_rows","cue_rows","reconciliation_cursor")) or
                        max(c["history_stamp"],c["inventory_stamp"],c["membership_stamp"]) > i["global_serial"] or
                        c["effective_epoch"] != max(i["shared_barrier"],c["history_stamp"],c["inventory_stamp"]) or
                        c["effective_membership_epoch"] != max(i["shared_barrier"],c["membership_stamp"]) or
                        (c["pending_materialized_events"] is not None and not nonnegative(c["pending_materialized_events"]))):
                    return False
            for t in sample["threads"].values():
                p = t["persisted_pass"]
                if p is None:
                    continue
                if not all(nonnegative(p[k]) for k in ("assessed","gaps","deferred","synthesis_pages","synthesis_through")):
                    return False
                if p["total"] is None:
                    if p["unvisited"] is not None or p["unassessed"] is not None or p["assessed"]:
                        return False
                elif (not nonnegative(p["total"]) or not nonnegative(p["unvisited"]) or
                      p["unvisited"] != p["total"]-p["assessed"]-p["gaps"]-p["deferred"] or
                      p["unassessed"] != p["total"]-p["assessed"] or p["synthesis_through"] > p["assessed"]):
                    return False
        return value == report(layout,value["samples"])
    except (KeyError,TypeError,ValueError,AttributeError,OverflowError):
        return False
