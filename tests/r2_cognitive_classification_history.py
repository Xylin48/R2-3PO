"""Read-only acceptance snapshots of ordinary classification history.

The caller owns one read transaction per store. These are test observers,
not runtime scans or assertions that the old source is still current.
"""
from collections import defaultdict
import sqlite3


def _positive(value):
    return type(value) is int and value > 0


def _blob(value, size):
    return isinstance(value, bytes) and len(value) == size


def classification_history(db: sqlite3.Connection, owner: str) -> dict[str, set[tuple]]:
    assert db.in_transaction, "classification snapshot requires an active read transaction"
    installed = {row[0] for row in db.execute(
        "SELECT name FROM main.sqlite_schema WHERE type='table'")}
    history = {}
    if owner == "workspace" and "ci_concept_reasoning" in installed:
        headers = db.execute(
            "SELECT r.id,r.thread,r.version,r.wait,r.note,r.polarity,r.generation,r.native_id,"
            "r.observation,r.revision,r.digest,r.quote_offset,r.quote_length,c.candidate,"
            "c.target,c.journal,c.digest,r.status FROM ci_concept_reasoning r "
            "LEFT JOIN ci_concept_checkpoint c USING(thread,version) WHERE r.polarity<>0"
        ).fetchall()
        slots = defaultdict(list)
        for row in db.execute(
            "SELECT s.receipt,s.slot,s.generation,s.native_id,s.observation,s.revision,s.digest "
            "FROM ci_concept_reasoning_source s JOIN ci_concept_reasoning r ON r.id=s.receipt "
            "WHERE r.polarity<>0 ORDER BY s.receipt,s.slot"
        ):
            slots[row[0]].append(row[1:])
        comparisons = defaultdict(list)
        if "ci_concept_comparison_receipt" in installed:
            for row in db.execute(
                "SELECT c.receipt,c.thread,c.version,c.candidate,c.cue,c.generation,c.native_id,c.slot,c.reason "
                "FROM ci_concept_comparison_receipt c JOIN ci_concept_reasoning r ON r.id=c.receipt "
                "WHERE r.polarity<>0"
            ):
                comparisons[row[0]].append(row[1:])
        decisions, terminal, applied = set(), set(), set()
        for row in headers:
            (receipt, thread, version, wait, note, polarity, generation, native,
             observation, revision, digest, offset, length, candidate, target,
             journal, review, status) = row
            assert all(map(_positive, (receipt, thread, version, native, revision, candidate))), row
            assert type(wait) is int and wait in (0, 1) and type(polarity) is int and polarity in (-1, 1), row
            assert isinstance(note, str) and 0 < len(note.encode()) <= 1024 and "\0" not in note, row
            assert type(observation) is int and observation >= revision, row
            assert all(_blob(token, 16) and any(token) for token in (generation, target, journal)), row
            assert _blob(digest, 32) and _blob(review, 32), row
            assert type(offset) is int and offset >= 0 and _positive(length) and length <= 512, row
            assert type(status) is int and status in (1, 2, 3, 4), row
            supplied = tuple(slots[receipt])
            assert 1 <= len(supplied) <= 3 and len({s[1:3] for s in supplied}) == len(supplied), row
            for position, slot in enumerate(supplied, 1):
                number, gen, event, obs, rev, dg = slot
                assert type(number) is int and number == position, slot
                assert _blob(gen, 16) and any(gen) and _positive(event) and _positive(rev), slot
                assert type(obs) is int and obs >= rev and _blob(dg, 32), slot
            assert sum(slot[1:] == (generation, native, observation, revision, digest)
                       for slot in supplied) == 1, row
            comparison = tuple(comparisons[receipt])
            assert len(comparison) <= 1, comparison
            if comparison:
                th, ver, cand, cue, gen, event, slot, reason = comparison[0]
                assert (th, ver, cand) == (thread, version, candidate) and _positive(cue), comparison
                assert _blob(gen, 16) and any(gen) and _positive(event), comparison
                assert type(reason) is int and reason in (0, 1, 2), comparison
                if reason == 0:
                    assert _positive(slot) and slot <= len(supplied) and supplied[slot - 1][1:3] == (gen, event), comparison
                else:
                    assert slot is None, comparison
            # Group the complete slot and comparison sets under the header:
            # adding a premise to an old decision is a mutation as well.
            decisions.add((*row[:-1], supplied, comparison))
            if status != 1:
                terminal.add((receipt, status))
            if status == 2:
                applied.add((candidate, generation, native, revision, digest, polarity))
        assert len(decisions) == len(headers) == len({row[0] for row in headers})
        history.update(classification_decisions=decisions, classification_terminal=terminal,
                       classification_applied=applied)
    elif owner == "index" and "ci_candidate_evidence" in installed:
        rows = db.execute(
            "SELECT e.id,e.candidate,e.evidence,e.root,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
            "e.polarity,e.basis,a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
            "FROM ci_candidate_evidence e LEFT JOIN ci_ref a ON a.id=e.evidence "
            "LEFT JOIN ci_ref b ON b.id=e.root"
        ).fetchall()
        direct = set()
        for row in rows:
            eid, candidate, ev, root, er, rr, ed, rd, polarity, basis, ag, ao, ai, bg, bo, bi = row
            assert all(map(_positive, (eid, candidate, ev, root, er, rr, ai, bi))), row
            assert _blob(ag, 16) and any(ag) and ag == bg and ai == bi and type(bo) is int and bo == 2, row
            assert type(ao) is int, row
            assert _blob(ed, 32) and _blob(rd, 32), row
            assert type(polarity) is int and polarity in (-1, 1) and type(basis) is int, row
            if basis == 1:
                assert ao == 2 and ev == root and er == rr and ed == rd, row
                key = (candidate, ag, ai, er, ed, polarity)
                assert key not in direct, row
                direct.add(key)
            else:
                assert basis == 2 and ao == 5, row
        assert len(rows) == len({row[0] for row in rows})
        history.update(classification_lineages=set(rows), classification_destinations=direct)
    return history


def verify_classification_history(history: dict[str, set[tuple]]) -> None:
    # Workspace is observed before index; an acknowledged classification
    # must already have committed its historical destination. Pending is
    # allowed to have either no result or an unacknowledged exact result.
    if not history.get("classification_applied", set()) <= history.get("classification_destinations", set()):
        raise AssertionError("Applied classification lost its exact destination lineage")
