"""Read-only mixed-workload progress observer, not a runtime source refresh."""
from contextlib import closing
from pathlib import Path
import sqlite3


def ro(path: Path):
    return sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True, timeout=5)


def positive(value):
    return type(value) is int and value > 0


def blob(value, size):
    return isinstance(value, bytes) and len(value) == size


def generation_of(workspace):
    with closing(ro(workspace / "R2" / "r2_memory.db")) as native:
        ((generation,),) = native.execute("SELECT generation FROM r2_ci_store_identity WHERE id=1").fetchall()
    assert blob(generation, 16) and any(generation)
    return generation


def progress(workspace: Path, cohorts: dict[str, set[int]], *, trace_cohorts=(), prepared_layout: bool = False, single_layout: bool = False) -> dict:
    """Distinguish exact historical delivery from latest observed content.

    Observe queue first, index second. The acknowledged destination must
    already exist in the later snapshot; concurrent new admissions may
    cause a conservative undercount until the next poll. Native revisions
    are observations, not proof of an unobserved physical source change.
    The fixture separately preserves exact native records at shutdown.
    """
    trace_cohorts = tuple(trace_cohorts)
    assert all(name in cohorts for name in trace_cohorts)
    traced = set().union(*(cohorts[name] for name in trace_cohorts))
    generation = generation_of(workspace)
    with closing(ro(workspace / ("cognitive-single/roles.db" if single_layout else "cognitive-queue.db"))) as queue:
        queue.execute("BEGIN")
        ((token, target),) = queue.execute("SELECT token,target FROM ci_queue_meta WHERE id=1").fetchall()
        assert all(blob(v, 16) and any(v) for v in (token, target))
        jobs = queue.execute("SELECT native_id,revision,digest,episode,state,observation FROM ci_job "
                             "WHERE generation=? AND owner=2 AND method=1", (generation,)).fetchall()
        states = dict(queue.execute("SELECT state,count(*) FROM ci_job GROUP BY state"))
    index_path = workspace / ("cognitive-single/roles.db" if single_layout else "cognitive-prepared/episodic.db" if prepared_layout else "cognitive-index.db")
    with closing(ro(index_path)) as index:
        index.execute("BEGIN")
        assert index.execute("SELECT token FROM ci_consolidation_meta WHERE id=1").fetchall() == [(target,)]
        raw_receipts = index.execute(
            "SELECT t.native_id,t.revision,t.digest,t.episode,e.kind,r.generation,r.owner,r.native_id,m.role "
            "FROM ci_turn_receipt t LEFT JOIN ci_episode e ON e.id=t.episode "
            "LEFT JOIN ci_ref r ON r.id=e.anchor_ref LEFT JOIN ci_member m "
            "ON m.episode_id=e.id AND m.ref_id=r.id AND m.role=1 "
            "WHERE t.generation=? AND t.owner=2 AND t.method=1", (generation,)).fetchall()
        revisions = index.execute("SELECT native_id,observation,revision,status,known,format,digest "
                                  "FROM ci_source_revision WHERE generation=? AND owner=2", (generation,)).fetchall()
        cursors = index.execute("SELECT s.after_id,s.through_id FROM ci_turn_feed f "
                                "JOIN ci_turn_scan s ON s.id=f.scan_id "
                                "WHERE f.queue=? AND s.generation=?", (token, generation)).fetchall()
    assert generation_of(workspace) == generation, "Native generation changed during progress sampling"
    assert len(cursors) <= 1
    cursor = cursors[0] if cursors else None
    if cursor is not None:
        after, through = cursor
        assert type(after) is int and type(through) is int and 0 <= after <= through, cursor
    receipts = set()
    receipt_inputs = set()
    for row in raw_receipts:
        event, revision, digest, episode, kind, gen, owner, native_id, role = row
        assert positive(event) and positive(revision) and blob(digest, 32) and positive(episode), row
        assert (kind, gen, owner, native_id, role) == ("conversation_turn", generation, 2, event, 1), row
        assert row[:3] not in receipt_inputs, row
        receipt_inputs.add(row[:3])
        receipts.add(row[:4])
    current = {}
    seen_revisions = set()
    for row in revisions:
        event, observation, revision, status, known, fmt, digest = row
        assert positive(event) and positive(observation) and type(revision) is int and 0 <= revision <= observation, row
        assert all(type(v) is int for v in (status, known, fmt)) and 1 <= status <= 6 and 0 <= known <= 2 and fmt == 1, row
        assert (known == 0) == (revision == 0) and (status != 1 or known == 1) and (status != 2 or known == 2), row
        assert blob(digest, 32) if known == 1 else digest is None, row
        assert event not in seen_revisions, row
        seen_revisions.add(event)
        if status == 1:
            current[event] = (revision, digest, observation)
    admitted, current_admitted, acknowledged, current_acked = set(), set(), set(), set()
    seen_jobs = set()
    for row in jobs:
        event, revision, digest, episode, state, observation = row
        assert positive(event) and positive(revision) and blob(digest, 32), row
        assert type(state) is int and 1 <= state <= 5 and type(observation) is int and observation >= revision, row
        assert positive(episode) if state == 5 else episode is None, row
        assert row[:3] not in seen_jobs, row
        seen_jobs.add(row[:3])
        admitted.add(event)
        latest = current.get(event)
        same = latest is not None and latest[:2] == (revision, digest) and latest[2] >= observation
        if same and state != 4:
            current_admitted.add(event)
        if state == 5:
            acknowledged.add(row[:4])
            if same:
                current_acked.add(row[:4])
    assert acknowledged <= receipts, "Acknowledged job lost its exact destination receipt"
    historical_done = {row[0] for row in acknowledged}
    done = {row[0] for row in current_acked}
    published = {row[0] for row in receipts}
    current_published = {event for event, revision, digest, _ in receipts
                         if event in current and current[event][:2] == (revision, digest)}
    result = {"feed": cursor, "job_states": states,
            "cohorts": {name: {"total": len(ids), "admitted": len(ids & current_admitted),
                              "published": len(ids & current_published), "acknowledged": len(ids & done),
                              "remaining": len(ids - done), "observed_current": len(ids & current.keys()),
                              "historical_admitted": len(ids & admitted),
                              "historical_published": len(ids & published),
                              "historical_acknowledged": len(ids & historical_done),
                              "historical_only": len(ids & (historical_done - done))}
                        for name, ids in cohorts.items()}}
    if trace_cohorts:
        # Only resolved, exact current revision identities are eligible.
        # The observer never substitutes a historical receipt for a
        # changed or unavailable source, and never claims a commit time.
        result["event_stages"] = {
            event: ({"revision": current[event][0], "digest": current[event][1].hex(),
                     "admitted": event in current_admitted, "published": event in current_published,
                     "acknowledged": event in done} if event in current else None)
            for event in sorted(traced)
        }
    return result


def recent_priority_witness(result, historical, appended):
    """Conservative evidence of admission beyond an unfinished historical scan.

    Only independently appended native turns qualify, not direct foreground
    admissions. The queue snapshot preceded the index snapshot. This is
    sampled evidence, not a claim about the scheduler's exact execution order.
    """
    cursor = result["feed"]
    if not cursor or not historical or not appended:
        return None
    after, through = cursor
    if not after < through or not any(after < event <= through for event in historical):
        return None
    if not result["cohorts"]["historical"]["remaining"]:
        return None
    stages = result.get("event_stages", {})
    for event in sorted(appended):
        if event <= max(through, max(historical)):
            continue
        stage = stages.get(event)
        if stage is not None and stage["admitted"]:
            return {"event": event, "revision": stage["revision"], "digest": stage["digest"],
                    "feed_after": after, "feed_through": through,
                    "historical_remaining": result["cohorts"]["historical"]["remaining"],
                    "published": stage["published"], "acknowledged": stage["acknowledged"]}
    return None
