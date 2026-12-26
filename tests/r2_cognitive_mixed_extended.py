#!/usr/bin/env python3
"""Exercise seeded extended adoption in the real R2 process under mixed native load."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing, contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import (await_condition, durable_history, native_snapshot,
                                       native_owner_history, preserve_history, ro, run_case)
from r2_cognitive_native_conversation_receipt import (
    native_conversation_receipt, preserve_conversation_receipt, require_complete_archive,
)
from r2_cognitive_installed_native_seed import template_receipt, verify_installed_seed
from r2_cognitive_native_installation_receipt import (INITIALIZED, OWNERS, native_installation_receipt,
                                                      preserve_native_installation)
from r2_cognitive_native_writer import summarize_writes
from r2_cognitive_single_file import audit
from r2_cognitive_mixed_workload import append_corpus, measured_topic, progress, scheduler_metrics, stop_trial, timed_append
from r2_cognitive_drain_observation import observe_live_drain
from r2_cognitive_pending_compatibility import compile_fixture
from r2_cognitive_layout_fixture import layout_flags, activate_environment, projection_receipt, projection_quiet, physical_paths
from r2_cognitive_workload_receipts import corpus_receipt, foreground_request
from r2_cognitive_semantic_backlog import snapshot as semantic_snapshot, report as semantic_report
from r2_cognitive_host_review import (review_choice, verify_review, deferred_restart_choice,
    deferred_restart_snapshot, verify_deferred_restart)

PENDING, APPLIED, OBSOLETE = 1, 2, 3


def semantic_path(workspace: Path, role: str, layout="three-file") -> Path:
    """Semantic knowledge is not the canonical episodic owner in a split."""
    if layout not in ("three-file", "four-file", "one-file"):
        raise ValueError("semantic fixture requires enabled layout")
    if role not in ("workspace", "queue", "knowledge"):
        raise ValueError("unknown semantic fixture owner")
    paths = physical_paths(layout)
    if layout == "one-file":
        return workspace / paths["combined"]
    if layout == "four-file":
        return workspace / paths[role]
    return workspace / paths["index" if role == "knowledge" else role]


def adoption_state(workspace: Path, layout="three-file", *, allow_unstarted=False) -> int:
    with closing(ro(semantic_path(workspace, "workspace", layout))) as db:
        rows = db.execute("SELECT state FROM ci_extended_decision_v1").fetchall()
    if allow_unstarted and not rows:
        return 0
    ((state,),) = rows
    return state


def extended_status(workspace: Path, layout="three-file", *, allow_unstarted=False) -> tuple[int, int, int]:
    state = adoption_state(workspace, layout, allow_unstarted=allow_unstarted)
    with closing(ro(semantic_path(workspace, "knowledge", layout))) as db, db:
        db.execute("BEGIN")
        (published,) = db.execute("SELECT count(*) FROM ci_extended_result_v1").fetchone()
        (observations,) = db.execute("SELECT count(*) FROM ci_extended_delivery_source_v1").fetchone()
    return state, published, observations


INSTALLED_MARKER = "Original mixed adoption native installation fixture turn."


def file_sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def seed(base: Path, binary: Path, url: str, boundary: int, *, installed_native=False, sanitize=False) -> Path:
    workspace = base / "workspace"
    native = workspace / "R2" / "r2_memory.db"
    os.environ["R2_TEST_COGNITIVE"] = "0"
    if installed_native:
        # Exercise the actual native foreground owner before any derived seed.
        run_case(binary, workspace, url, INSTALLED_MARKER, False, False,
                 base / "bootstrap.log", 600)
    else:
        with (base / "bootstrap.log").open("w") as log:
            subprocess.run([str(binary)], cwd=workspace, env=fixture.runtime_environment(workspace, url, 8192),
                           input="exit\n", text=True, stdout=log, stderr=subprocess.STDOUT,
                           check=True, timeout=45)
    seeded = base / "seeded"
    seeded.mkdir()
    cloned_native = seeded / "native.db"
    if installed_native:
        before = native_installation_receipt(workspace)
        rows, _ = native_snapshot(workspace)
        assert len([row for row in rows.values() if row[-2:] == (INSTALLED_MARKER, fixture.REPLY)]) == 1
        companions = {name: file_sha256(native.parent / name)
                      for name in (*OWNERS, INITIALIZED) if name != native.name}
        template = base / "native-sealed"
        audit.create_snapshot_set(native.parent, template)
        seal = template_receipt(template)
        shutil.copy2(template / native.name, cloned_native)
    else:
        # Retain the existing schema-only experimental fixture as the default.
        with closing(ro(native)) as source, closing(sqlite3.connect(cloned_native)) as target:
            for (sql,) in source.execute("SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL "
                                         "AND name NOT LIKE 'sqlite_%' ORDER BY rowid"):
                target.execute(sql)
            target.commit()
    seeder = base / "seed-semantic"
    compile_fixture(fixture.REPO / "tests/cognitive_extended_semantic_runtime.c",
                    fixture.REPO, seeder, sanitize=sanitize)
    subprocess.run([str(seeder), "--seed-installed" if installed_native else "--seed-executable",
                    str(seeded), str(boundary)], check=True, timeout=240)
    if installed_native:
        native_base = verify_installed_seed(template / native.name, cloned_native)
        # Populate the stopped private owner through SQLite rather than replacing
        # its inode. No live installation is involved. The detached seal remains
        # an independent pre-seed witness and is never opened for writing.
        with closing(ro(cloned_native)) as source, closing(sqlite3.connect(
                native.absolute().as_uri() + "?mode=rw", uri=True, timeout=10)) as target:
            source.backup(target)
        assert verify_installed_seed(template / native.name, native) == native_base
        after = native_installation_receipt(workspace)
        preserve_native_installation(before, after, "mixed-adoption/installed-seed")
        assert companions == {name: file_sha256(native.parent / name) for name in companions}
        assert template_receipt(template) == seal
        with (base / "installed-seed.json").open("x", encoding="utf-8") as stream:
            json.dump({"native_base": native_base, "template": seal,
                       "native_installation_before": before, "native_installation_after": after,
                       "unchanged_companion_sha256": companions,
                       "seeder_sha256": file_sha256(seeder), "core_sha256": file_sha256(binary)},
                      stream, indent=2, allow_nan=False)
            stream.write("\n")
    else:
        cloned_native.replace(native)
    for filename, owner in (("work", "workspace"), ("queue", "queue"), ("index", "index")):
        (seeded / filename).replace(workspace / f"cognitive-{owner}.db")
    return workspace


def talk_while_appending(process, log_path: Path, workspace: Path,
                         cohorts: dict[str, set[int]], markers: set[str], phase: int,
                         turns: int, interval: float) -> int:
    origin = time.monotonic()
    writes, foreground = [], []
    assert process.stdin is not None
    with ThreadPoolExecutor(max_workers=1) as writer:
        for turn in range(turns):
            if turn and interval:
                time.sleep(interval)
            marker = f"Mixed adoption fixture pass {phase} turn {turn}"
            markers.add(marker)
            sent = time.monotonic()
            process.stdin.write("talk " + marker + "\n")
            process.stdin.flush()
            native_write = writer.submit(timed_append, workspace, len(cohorts["appended"]), 1)
            await_condition(process, log_path, lambda: log_path.read_text(errors="replace").count(
                "R2-3PO: " + fixture.REPLY) > turn)
            answered = time.monotonic()
            write = native_write.result()
            assert not (write.ids & cohorts["appended"])
            cohorts["appended"].update(write.ids)
            writes.append(write)
            foreground.append((sent, answered))
    summary = summarize_writes(writes, foreground, origin)
    assert summary["transactions"] == turns and summary["rows"] == turns
    overlaps = summary["transactions_overlapping_foreground"]
    assert overlaps, "No acquired native write transaction overlapped a foreground reply"
    return overlaps


def refresh_foreground(workspace: Path, markers: set[str], cohorts: dict[str, set[int]]) -> None:
    rows, _ = native_snapshot(workspace)
    turns = {key: row for key, row in rows.items() if row[-2] in markers}
    assert len(turns) == len(markers) and {row[-2] for row in turns.values()} == markers
    assert all(row[-1] == fixture.REPLY for row in turns.values())
    cohorts["foreground"] = set(turns)


RECALL_QUERY = "What did we learn across the reported preferences?"
PRESSURE_CUES = ("copperplate", "amberwheel", "spindlecase", "filterbasket")
PRESSURE_QUERY = "Copperplate amberwheel spindlecase filterbasket reported preferences?"
PRESSURE_PLAN = "\n".join((*PRESSURE_CUES, "reported", "preference"))
FEEDBACK_QUERY = "Reported preference update: I changed my preference; the earlier reported preference no longer applies."
CROWDED_FEEDBACK_QUERY = "Copperplate amberwheel spindlecase filterbasket. " + FEEDBACK_QUERY
DISPUTED_QUERY = "Does the original reported preference still describe the current situation?"
REASONING_PREFIX = "Review your provisional concept using the supplied historical user utterances"


def feedback_choice(payload: str, candidate: int, query: str, event: int) -> str | None:
    """Script a classification only for the exact new, selected native comparison.

    This tests transport, attribution, persistence and revision, not the
    ability of an independent language model to infer a contradiction.
    """
    try:
        data = json.loads(payload)
    except (ValueError, TypeError):
        return None
    if not isinstance(data, dict) or type(data.get("candidate")) is not int or data["candidate"] != candidate:
        return None
    contradicting = data.get("observed_contradicting_roots", 0)
    if type(contradicting) is not int or contradicting < 0:
        return None
    if data.get("adoption_state") == "disputed" or contradicting > 0:
        return json.dumps({"wait": True, "note": "Retain the recorded disagreement.", "classification": None})
    rows = data.get("utterances", [])
    if not isinstance(rows, list):
        return None
    matching = [row for row in rows if isinstance(row, dict)
                and type(row.get("native_event")) is int and row["native_event"] == event
                and row.get("user_text") == query
                and type(row.get("source_revision")) is int and row["source_revision"] > 0
                and row.get("retrieval_comparison") is True and row.get("rotating_comparison") is True]
    cue = data.get("selected_comparison_cue")
    if (len(matching) == 1 and type(cue) is int and cue > 0
            and data.get("comparison_attention") == "supplied utterance"):
        slot = matching[0].get("slot")
        if type(slot) is int and 1 <= slot <= 3:
            return json.dumps({"wait": True, "note": "The new report contradicts the earlier preference.",
                               "classification": {"slot": slot, "polarity": -1, "quote": query}})
    return json.dumps({"wait": False, "note": "Continue considering native comparisons.", "classification": None})


def feedback_choice_from_native(payload: str, workspace: Path, generation: bytes,
                                candidate: int, query: str, reply: str) -> str | None:
    """Bind a scripted response to a committed native turn, even if
    reasoning starts before the foreground observer finishes polling.
    Never assume the new event ID from a sequence counter or the model.
    """
    with closing(ro(workspace / "R2" / "r2_memory.db")) as db, db:
        db.execute("BEGIN")
        assert db.execute("SELECT generation FROM r2_ci_store_identity WHERE id=1").fetchall() == [(generation,)]
        turns = db.execute("SELECT c.event_id,c.assistant_text FROM r2_log_conversations c "
                           "JOIN r2_log_events e ON e.id=c.event_id WHERE c.user_text=?", (query,)).fetchall()
        if not turns:
            return None
        assert len(turns) == 1, turns
        event, answer = turns[0]
        assert type(event) is int and event > 0 and answer == reply, turns
    return feedback_choice(payload, candidate, query, event)


def feedback_delivery(workspace: Path, generation: bytes, candidate: int, event: int,
                      query: str, *, layout="three-file") -> dict | None:
    """Observe the real cross-store path. Never create a derived receipt."""
    with closing(ro(semantic_path(workspace, "queue", layout))) as db, db:
        db.execute("BEGIN")
        ((queue_token,),) = db.execute("SELECT token FROM ci_queue_meta WHERE id=1").fetchall()
        offers = db.execute("SELECT id,prior_id,state,candidate FROM ci_formation_offer "
                            "WHERE generation=? AND turn_id=?", (generation, event)).fetchall()
    if not offers:
        return None
    assert len(offers) == 1, offers
    offer, anchor, state, proposed = offers[0]
    assert state in (1, 2) and proposed is None, offers
    with closing(ro(semantic_path(workspace, "knowledge", layout))) as db, db:
        db.execute("BEGIN")
        ((prior, turn),) = db.execute("SELECT prior_id,turn_id FROM ci_formation_result "
                                      "WHERE candidate=?", (candidate,)).fetchall()
        assert anchor in (prior, turn), (anchor, prior, turn)
        if state != 2:
            return None
        ((revision, digest, proposal),) = db.execute(
            "SELECT turn_revision,turn_digest,candidate FROM ci_formation_result "
            "WHERE queue=? AND offer=? AND generation=? AND prior_id=? AND turn_id=?",
            (queue_token, offer, generation, anchor, event)).fetchall()
        assert proposal is None and revision > 0 and len(digest) == 32
        cues = db.execute("SELECT c.id FROM ci_candidate_cue c JOIN ci_ref s ON s.id=c.source "
                          "JOIN ci_ref a ON a.id=c.anchor WHERE c.candidate=? AND c.queue=? AND c.offer=? "
                          "AND s.generation=? AND s.owner=2 AND s.native_id=? "
                          "AND a.generation=? AND a.owner=2 AND a.native_id=?",
                          (candidate, queue_token, offer, generation, event, generation, anchor)).fetchall()
        if not cues:
            return None
        ((cue,),) = cues
        classified = db.execute("SELECT e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,e.polarity,e.root=e.evidence "
                                "FROM ci_candidate_evidence e JOIN ci_ref s ON s.id=e.evidence "
                                "WHERE e.candidate=? AND s.generation=? "
                                "AND s.owner=2 AND s.native_id=?", (candidate, generation, event)).fetchall()
    if not classified:
        return None
    assert classified == [(revision, revision, digest, digest, -1, 1)], classified
    with closing(ro(semantic_path(workspace, "workspace", layout))) as db, db:
        db.execute("BEGIN")
        receipts = db.execute("SELECT r.id,r.status,r.revision,r.digest,r.quote_offset,r.quote_length,"
                              "s.slot,s.revision,s.digest,c.cue,c.reason "
                              "FROM ci_concept_reasoning r JOIN ci_concept_checkpoint k "
                              "ON k.thread=r.thread AND k.version=r.version "
                              "JOIN ci_concept_reasoning_source s ON s.receipt=r.id "
                              "AND s.generation=r.generation AND s.native_id=r.native_id "
                              "JOIN ci_concept_comparison_receipt c ON c.receipt=r.id AND c.slot=s.slot "
                              "AND c.generation=s.generation AND c.native_id=s.native_id AND c.candidate=k.candidate "
                              "WHERE k.candidate=? AND r.generation=? AND r.native_id=? AND r.polarity=-1 "
                              "ORDER BY r.id",
                              (candidate, generation, event)).fetchall()
    # An obsolete attempt is retained when its review changes before
    # publication. Require the same native attribution for every attempt
    # and exactly one current receipt after any obsolete predecessors.
    expected = (revision, digest, 0, len(query.encode("utf-8")), revision, digest, cue, 0)
    current = None
    for attempt in receipts:
        receipt_id, disposition, rev, dg, offset, length, slot, sr, sd, selected, reason = attempt
        assert (rev, dg, offset, length, sr, sd, selected, reason) == expected, receipts
        assert 1 <= slot <= 3, receipts
        if disposition == OBSOLETE:
            assert current is None, receipts
        else:
            assert disposition in (PENDING, APPLIED) and current is None, receipts
            current = receipt_id, disposition, slot
    if current is None:
        return None
    receipt, status, slot = current
    if status != APPLIED:
        return None
    return {"offer": offer, "anchor": anchor, "event": event, "cue": cue,
            "reasoning_receipt": receipt, "source_revision": revision, "slot": slot}


def verify_feedback_model_input(requests: list[dict], receipt: dict, candidate: int,
                                query: str, anchor_text: str) -> None:
    """Require actual formation and reasoning input matching the delivered identity."""
    formation = reasoning = False
    for request in requests:
        messages = request.get("messages", [])
        if not messages:
            continue
        policy = messages[0].get("content", "")
        if not policy.startswith(("Consider whether these two historical utterances", REASONING_PREFIX)):
            continue
        try:
            data = json.loads(messages[-1]["content"])
        except (KeyError, TypeError, ValueError):
            continue
        if not isinstance(data, dict):
            continue
        if policy.startswith("Consider whether these two historical utterances"):
            formation |= (data.get("prior_event") == receipt["anchor"]
                          and data.get("prior_user_text") == anchor_text
                          and data.get("current_event") == receipt["event"]
                          and data.get("current_user_text") == query)
        else:
            choice = feedback_choice(messages[-1]["content"], candidate, query, receipt["event"])
            expected = {"slot": receipt["slot"], "polarity": -1, "quote": query}
            if choice is None or json.loads(choice)["classification"] != expected:
                continue
            reasoning |= (data.get("selected_comparison_cue") == receipt["cue"]
                          and any(row.get("slot") == receipt["slot"]
                                  and row.get("source_revision") == receipt["source_revision"]
                                  for row in data["utterances"] if isinstance(row, dict)))
    assert formation, "No actual formation input matched the delivered native pair"
    assert reasoning, "No actual reasoning input matched the delivered comparison receipt"


def seed_recall_pressure(workspace: Path) -> set[int]:
    """Twelve distinct, unclassified native topic matches, three per cue.
    No candidate, relation, workspace receipt or derived row is created."""
    ids = set()
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db", timeout=10)) as db, db:
        for cue in PRESSURE_CUES:
            for i in range(3):
                user = f"{cue} historical observation {i}."
                reply = "Recorded observation."
                details = f"USER SAID:\n{user}\nR2 REPLIED:\n{reply}"
                event = db.execute(
                    "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,details,source) "
                    "VALUES('2026-12-10 00:00:00','2026-12-10 00:00:00',1,'conversation','conversation_turn',"
                    "'topic pressure fixture',?,'r2_talk');", (details,)
                ).lastrowid
                db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?)",
                           (event, user, reply))
                ids.add(event)
    assert len(ids) == 12
    return ids


def verify_bound_adoption_context(supplied: str, trace: list[str], rows: dict[int, tuple],
                                  result_id: int, crowd_recall: bool) -> dict:
    """Require the exact native cue used by the current adopted result.

    The seeded original conversations are archived rows without duplicate
    event details. Their native renderer supplies one contiguous labeled
    block containing the event ID and both original utterances.
    """
    diagnostics = [line for line in trace
                   if "Foreground relation lookup" in line or
                      "Bound relation allocation" in line or
                      "stage=conversation-answer" in line]
    receipt = f"Extended adoption receipt in index={result_id}; observed historical roots=53."
    assert receipt in supplied and "A revisable scoped pattern across the supplied preferences." in supplied, (
        f"Missing current adoption {result_id}; "
        f"prior_reconsideration={'Prior extended adoption receipt=' in supplied}; "
        f"native_evidence={'Original user message: reported preference' in supplied}; "
        f"diagnostics={diagnostics!r}")
    # R2_CI_ADOPTION_CURRENT is 1; the trace must identify the same
    # independently published result as the actual model-bound metadata.
    matches = [re.search(r"rc=1 candidate=(\d+) adoption=(\d+) state=1 extended=1 "
                         r"fresh=(\d+)/(\d+) cue=(\d+) position=(\d+)\.", line)
               for line in diagnostics if "Foreground relation lookup" in line]
    matched = [tuple(map(int, match.groups())) for match in matches if match]
    assert len(matched) == 1, diagnostics
    candidate, adoption, checked, needed, cue, position = matched[0]
    assert candidate > 0 and adoption == result_id and 0 < checked == needed <= 6, matched
    assert position > (12 if crowd_recall else 0), matched
    assert any("Bound relation allocation relation=1 native_cue=1 pair=1." in line
               for line in diagnostics), diagnostics
    assert any("stage=conversation-answer" in line and "learned_relation=1" in line
               for line in diagnostics), diagnostics
    assert cue in rows and rows[cue][-2].startswith("reported preference "), rows.get(cue)
    original_user, original_reply = rows[cue][-2:]
    original = (f"  Archived conversation [{cue}] (historical dialogue):\n"
                f"    Original user message: {original_user}\n"
                f"    Original R2 response: {original_reply}\n")
    assert f"Related scoped relation {candidate} (Life Log cue {cue}):" in supplied, diagnostics
    assert original in supplied, f"Missing exact native archive block for cue {cue}"
    return {"candidate": candidate, "result": adoption, "cue": cue,
            "position": position, "verified_sources": checked}


def verify_foreground_recall(process, log_path: Path, workspace: Path, expected: int,
                             crowd_recall: bool = False, *, query: str | None = None,
                             disputed_receipt: dict | None = None, layout="three-file") -> dict | None:
    assert process.stdin is not None
    with fixture.LocalOllama.lock:
        start = len(fixture.LocalOllama.requests)
    query = query or (PRESSURE_QUERY if crowd_recall else RECALL_QUERY)
    log_start = len(log_path.read_text(errors="replace").splitlines())
    sent = time.monotonic()
    process.stdin.write("talk " + query + "\n")
    process.stdin.flush()
    def recorded():
        rows, _ = native_snapshot(workspace)
        return [row[-1] for row in rows.values() if row[-2] == query] == [fixture.REPLY]
    await_condition(process, log_path, recorded)
    visible_ms = (time.monotonic() - sent) * 1000
    with fixture.LocalOllama.lock:
        recalls = [request["messages"] for request in fixture.LocalOllama.requests[start:]
                   if request["messages"][0]["content"].startswith(fixture.CONVERSATION_POLICIES)
                   and request["messages"][-1]["content"] == query]
        planners = [request for request in fixture.LocalOllama.requests[start:]
                    if "internal associative-memory retrieval planner" in request["messages"][0]["content"]
                    and request["messages"][-1]["content"] == query]
    if crowd_recall:
        assert len(planners) == 1, "The deterministic pressure plan must be requested through native inference"
    assert len(recalls) == 1
    supplied = "\n".join(message["content"] for message in recalls[0] if message["role"] == "system")
    if expected == APPLIED:
        with closing(ro(semantic_path(workspace, "knowledge", layout))) as db:
            ((result_id,),) = db.execute("SELECT id FROM ci_extended_result_v1").fetchall()
        trace = log_path.read_text(errors="replace").splitlines()[log_start:]
        rows, _ = native_snapshot(workspace)
        verified = verify_bound_adoption_context(supplied, trace, rows, result_id, crowd_recall)
        timing = measured_topic("\n".join(trace), True)
        assert timing["rendered"] and timing["observed"] >= verified["verified_sources"] - 2, timing
        if crowd_recall:
            assert timing["late"] > 0, timing
        ((event, _),) = [(key, row) for key, row in rows.items() if row[-2] == query]
        return {**verified, "topic_timing": timing, "event": event,
                "native_visible_ms": visible_ms}
    if disputed_receipt is not None:
        result = disputed_receipt["result"]
        candidate = disputed_receipt["candidate"]
        assert f"Prior extended adoption receipt={result}; adoption=disputed prior adoption." in supplied
        assert "Prior integrated interpretation is not current evidence." in supplied
        trace = log_path.read_text(errors="replace").splitlines()[log_start:]
        assert any(f"candidate={candidate} adoption={result} state=3 extended=1 " in line
                   for line in trace if "Foreground relation lookup" in line), trace
    else:
        assert "Original user message: reported preference" in supplied
    assert "Extended adoption receipt in index=" not in supplied
    assert "A revisable scoped pattern across the supplied preferences." not in supplied
    if disputed_receipt is not None:
        rows, _ = native_snapshot(workspace)
        ((event, row),) = [(key, row) for key, row in rows.items() if row[-2] == query]
        assert row[-1] == fixture.REPLY
        return {"event": event, "candidate": disputed_receipt["candidate"],
                "result": disputed_receipt["result"], "native_visible_ms": visible_ms}
    return None


MALFORMED_SOURCE_PREFIX = "reported preference 1 malformed fixture sentinel"
MALFORMED_SOURCE = MALFORMED_SOURCE_PREFIX + "\0untrusted tail"


def verify_malformed_recall_context(requests):
    matches = [payload for payload in requests if payload.get("messages") and
               payload["messages"][0]["content"].startswith(fixture.CONVERSATION_POLICIES) and
               payload["messages"][-1] == {"role": "user", "content": RECALL_QUERY}]
    if len(matches) != 1:
        raise ValueError("missing or ambiguous malformed-source recall request")
    context = "\n".join(message["content"] for message in matches[0]["messages"])
    if any(text in context for text in (
            MALFORMED_SOURCE_PREFIX, "untrusted tail", MALFORMED_SOURCE.encode("utf-8").hex())):
        raise ValueError("malformed native source reached the recall request")


def source_basis_receipt(workspace, layout, generation, event):
    """Read the canonical source revision, not a copied semantic projection."""
    paths = physical_paths(layout)
    role = "combined" if layout == "one-file" else "episodic" if layout == "four-file" else "index"
    with closing(ro(workspace / paths[role])) as db:
        rows = db.execute(
            "SELECT observation,revision,status,known,digest FROM ci_source_revision "
            "WHERE generation=? AND owner=2 AND native_id=?", (generation, event)).fetchall()
    if len(rows) != 1:
        raise ValueError("exact canonical source observation missing")
    observation, revision, status, known, digest = rows[0]
    if (type(observation) is not int or type(revision) is not int or
            not 0 < revision <= observation or type(status) is not int or not 1 <= status <= 6 or
            known not in (1, 2) or
            (known == 1 and (type(digest) is not bytes or len(digest) != 32)) or
            (known == 2 and digest is not None)):
        raise ValueError("invalid canonical source observation")
    return {"event": event, "generation": generation.hex(), "observation": observation,
            "revision": revision, "status": status, "known": known,
            "digest": digest.hex() if digest is not None else None}


def expected_seed_rows(initial_rows, event, fault):
    """The exact original scenario mutation, independent of executing it."""
    wanted = dict(initial_rows)
    if fault is None:
        return wanted
    if fault not in ("corrected", "missing", "malformed"):
        raise ValueError("unknown private source fault")
    expected = initial_rows.get(event)
    if expected is None or expected[-2:] != ("reported preference 1", "assistant interpretation"):
        raise ValueError("source fault must select the exact first seeded root")
    if fault == "missing":
        del wanted[event]
    elif fault == "corrected":
        wanted[event] = (*expected[:-1], "Corrected historical interpretation.")
    else:
        wanted[event] = (*expected[:-2], MALFORMED_SOURCE, expected[-1])
    return wanted


def inject_seed_source_fault(workspace, event, initial_rows, generation, fault):
    """Alter exactly one root only in an independently restored private fixture."""
    if fault is None:
        raise ValueError("unknown private source fault")
    wanted = expected_seed_rows(initial_rows, event, fault)
    expected = initial_rows[event]
    native = workspace / "R2" / "r2_memory.db"
    with closing(sqlite3.connect(native)) as db, db:
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("BEGIN IMMEDIATE")
        actual = db.execute(
            "SELECT e.category,e.event_type,e.source,c.user_text,c.assistant_text "
            "FROM r2_log_events e JOIN r2_log_conversations c ON c.event_id=e.id WHERE e.id=?",
            (event,)).fetchall()
        if actual != [expected] or db.execute(
                "SELECT generation FROM r2_ci_store_identity WHERE id=1").fetchall() != [(generation,)]:
            raise ValueError("private seed identity changed before fault")
        changes = db.total_changes
        if fault == "missing":
            # Root one has no sensory mirror (the original seed's mirror
            # belongs to root three). Do not cascade through unrelated rows.
            if db.execute("SELECT event_id FROM r2_sensory_journal WHERE event_id=?", (event,)).fetchall():
                raise ValueError("missing-root fixture unexpectedly has a sensory mirror")
            if (db.execute("DELETE FROM r2_log_conversations WHERE event_id=?", (event,)).rowcount != 1 or
                    db.execute("DELETE FROM r2_log_events WHERE id=?", (event,)).rowcount != 1 or
                    db.total_changes - changes != 2):
                raise ValueError("missing-root fault affected unrelated rows")
        else:
            field, value = (("assistant_text", "Corrected historical interpretation.")
                            if fault == "corrected" else ("user_text", MALFORMED_SOURCE))
            if (db.execute("UPDATE r2_log_conversations SET " + field + "=? WHERE event_id=?",
                           (value, event)).rowcount != 1 or db.total_changes - changes != 1):
                raise ValueError("source fault affected unrelated rows")
        if db.execute("PRAGMA foreign_key_check").fetchall():
            raise ValueError("private source fault violated native foreign keys")
    if native_snapshot(workspace) != (wanted, generation):
        raise ValueError("private source fault did not preserve all other native conversations")
    return wanted


def verify_source_fault(before, after, fault):
    if (before["event"], before["generation"]) != (after["event"], after["generation"]) or (
            before["status"], before["known"]) != (1, 1) or after["revision"] != before["revision"] + 1:
        raise ValueError("source fault did not advance the original native revision")
    if fault == "missing":
        if (after["status"], after["known"], after["digest"]) != (2, 2, None):
            raise ValueError("missing native source was not recorded as missing")
    elif fault in ("corrected", "malformed"):
        if after["known"] != 1 or after["digest"] == before["digest"]:
            raise ValueError("changed source did not retain its distinct payload digest")
    else:
        raise ValueError("unknown source fault")
    return {"kind": fault, "before": before, "after": after}


def verify_fault_conversations(before, after, root, fault):
    """An in-place correction retains its allocation; it is not a new turn."""
    if fault not in (None, "corrected", "missing", "malformed"):
        raise ValueError("unknown private source fault")
    old = {row["event_id"]: row for row in before["records"]}
    new = {row["event_id"]: row for row in after["records"]}
    if (len(old) != len(before["records"]) or len(new) != len(after["records"]) or
            before["sequences"] != after["sequences"]):
        raise ValueError("private source fault changed native allocation identity")
    if not fault:
        if before != after:
            raise ValueError("unchanged native seed differs")
        return
    if root not in old or set(new) != (set(old) - {root} if fault == "missing" else set(old)):
        raise ValueError("private source fault changed unexpected native turn identities")
    if any(old[event] != new[event] for event in old if event != root):
        raise ValueError("private source fault altered an unrelated native receipt")
    if fault != "missing":
        original, changed = old[root], new[root]
        if (original["immutable_sha256"] == changed["immutable_sha256"] or
                {k: v for k, v in original.items() if k != "immutable_sha256"} !=
                {k: v for k, v in changed.items() if k != "immutable_sha256"}):
            raise ValueError("changed source did not preserve its native archive identity")


def mixed_run(base: Path, binary: Path, url: str, args, *, layout="three-file", common=None, observer=None) -> dict:
    flags = layout_flags(layout)
    if layout == "disabled" or (layout != "three-file" and common is None):
        raise ValueError("alternate semantic host requires the common installed seed")
    if common is None:
        workspace = seed(base, binary, url, args.boundary, installed_native=getattr(args, "installed_native", False))
        installed = None
        template_path = base / "native-sealed"
        if getattr(args, "installed_native", False):
            installed = json.loads((base / "installed-seed.json").read_text(encoding="utf-8"))
    else:
        workspace = base / "workspace"
        installed = common["installed"]
        template_path = common["bootstrap_template"]
    def observed_history():
        return durable_history(workspace, **flags)
    def observed_progress(cohorts, **kwargs):
        return progress(workspace, cohorts, **flags, **kwargs)
    full_review = args.boundary == 6
    defer_review = getattr(args, "defer_review", False)
    if defer_review and not full_review:
        raise ValueError("deferred review requires the unstarted review seed")
    if full_review and (common is None or observer is None or args.correct_before_publication):
        raise ValueError("full host review requires an observed installed common seed")
    def status():
        return extended_status(workspace, layout, allow_unstarted=full_review)
    seed_base = installed["native_base"] if installed is not None else 0
    first_root = seed_base + 1
    initial = status()
    assert initial == (0 if full_review else PENDING, int(args.boundary == 4), 53 if args.boundary == 4 else 0)
    accepted = observed_history()
    review_receipt = None
    deferred_cut = reopened_cut = None
    if full_review:
        assert not accepted["extended_decisions"] and not accepted["workspace_accepted_frames"]
        with closing(ro(semantic_path(workspace, "workspace", layout))) as db:
            ((review_thread,),) = db.execute("SELECT id FROM ci_thread").fetchall()
        with closing(ro(semantic_path(workspace, "knowledge", layout))) as db:
            ((review_candidate,),) = db.execute(
                "SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
    else:
        assert len(accepted["extended_decisions"]) == 1 and accepted["workspace_accepted_frames"]
    native = workspace / "R2" / "r2_memory.db"
    initial_rows, generation = native_snapshot(workspace)
    assert generation
    roots = {event: row for event, row in initial_rows.items() if seed_base < event <= seed_base + 53}
    assert len(roots) == 53
    assert all(roots[seed_base + i][-2:] == (f"reported preference {i}", "assistant interpretation")
               for i in range(1, 54))
    if installed is None:
        assert len(initial_rows) == 53
    else:
        assert any(event <= seed_base and row[-2:] == (INSTALLED_MARKER, fixture.REPLY)
                   for event, row in initial_rows.items())
    fault = getattr(args, "source_fault", None) or ("corrected" if args.correct_before_publication else None)
    if fault not in (None, "corrected", "missing", "malformed") or (
            bool(fault) != args.correct_before_publication or
            (fault in ("missing", "malformed") and (common is None or args.boundary != 3))):
        raise ValueError("source fault requires the selected private pre-publication seed")
    expected = OBSOLETE if fault else APPLIED
    source_before = source_basis_receipt(workspace, layout, generation, first_root) if fault else None
    original_conversations = native_conversation_receipt(workspace) if common is not None else None
    if common is not None:
        require_complete_archive(original_conversations, initial_rows, "mixed-adoption/common-seed")
    original_owners = native_owner_history(workspace) if common is not None else None
    wanted_rows = (inject_seed_source_fault(workspace, first_root, initial_rows, generation, fault)
                   if fault else initial_rows)
    if common is not None:
        # Only the deliberately selected root can change. All remaining
        # archive IDs, metadata, allocation high-water and owner rows survive.
        current_conversations = native_conversation_receipt(workspace)
        require_complete_archive(current_conversations, wanted_rows, "mixed-adoption/post-fault")
        verify_fault_conversations(original_conversations, current_conversations, first_root, fault)
        post_fault_conversations = current_conversations
        assert native_owner_history(workspace) == original_owners
    historical = append_corpus(workspace, "historical", 0, args.history)
    if args.crowd_recall:
        pressure = seed_recall_pressure(workspace)
        assert not (historical & pressure)
        historical.update(pressure)
    original, _ = native_snapshot(workspace)
    semantic_samples = ([semantic_snapshot(workspace, layout, physical_paths(layout), "initial")]
                        if common is not None else [])
    initial_cohorts = {"seed": set(wanted_rows), "historical": set(historical)}
    initial_corpus = corpus_receipt(original, initial_cohorts, generation)
    assert all(original.get(key) == value for key, value in wanted_rows.items())
    assert set(original) == set(wanted_rows) | historical
    if common is not None:
        seeded_conversations = native_conversation_receipt(workspace)
        require_complete_archive(seeded_conversations, original, "mixed-adoption/initial-corpus")
        preserve_conversation_receipt(current_conversations, seeded_conversations, "mixed-adoption/initial-corpus")
        current_conversations = seeded_conversations
    cohorts = {"historical": historical | set(wanted_rows), "appended": set(), "foreground": set()}
    markers: set[str] = set()
    overlaps = 0
    recall_receipt = None
    feedback_receipt = None
    disputed_followup = None
    scheduler_reports = []
    stopped_native_conversations = []
    with fixture.LocalOllama.lock:
        model_request_start = len(fixture.LocalOllama.requests)
    os.environ["R2_TEST_COGNITIVE"] = "1"
    env = fixture.runtime_environment(workspace, url, 8192)
    activate_environment(env, layout)
    env["R2_COGNITIVE_SCHEDULER_TRACE"] = "1"
    def read_deferred_cut():
        with closing(ro(semantic_path(workspace, "workspace", layout))) as db:
            db.execute("BEGIN")
            return deferred_restart_snapshot(db, review_thread, review_candidate, seed_base, generation)
    for phase, turns in enumerate((2, args.turns)):
        if phase and defer_review:
            reopened_cut = read_deferred_cut()
            assert deferred_cut is not None and reopened_cut == deferred_cut
        if observer is not None:
            observer.set_phase("restart_process" if phase else "initial_process")
        log_path = base / f"phase-{phase}.log"
        if full_review:
            with fixture.LocalOllama.lock:
                fixture.LocalOllama.compatibility_reasoning = (
                    (lambda payload, first=(phase == 0): deferred_restart_choice(
                        payload, review_candidate, seed_base, before_restart=first))
                    if defer_review else
                    (lambda payload: review_choice(payload, review_candidate, seed_base)))
        with log_path.open("w") as output:
            process = subprocess.Popen([str(binary)], cwd=workspace, env=env, stdin=subprocess.PIPE,
                                       stdout=output, stderr=subprocess.STDOUT, text=True)
            try:
                await_condition(process, log_path, lambda: "R2-3PO ONLINE" in log_path.read_text(errors="replace"))
                overlaps += talk_while_appending(process, log_path, workspace, cohorts, markers,
                                                phase, turns, args.interval if phase else 0)
                refresh_foreground(workspace, markers, cohorts)
                if phase:
                    def completed():
                        stage = adoption_state(workspace, layout, allow_unstarted=full_review)
                        assert stage in ((0, PENDING, expected) if full_review else (PENDING, expected)), stage
                        if stage != expected:
                            return False
                        current = observed_progress(cohorts)["cohorts"]
                        return not current["appended"]["remaining"] and not current["foreground"]["remaining"]
                    # Status sampling is separate from the foreground
                    # reply measurement. Keep observer lock churn low.
                    await_condition(process, log_path, completed, timeout=args.wait_seconds,
                                    poll_interval=0.5)
                    if full_review:
                        # The accepted result, not the number of model calls,
                        # gates the transition to subsequent feedback.
                        with observer.lock:
                            records = list(observer.records)
                        with closing(ro(semantic_path(workspace, "workspace", layout))) as db:
                            db.execute("BEGIN")
                            review_receipt = verify_review(db, records, review_thread, review_candidate,
                                                           seed_base, generation, defer=defer_review)
                        if defer_review:
                            review_receipt["restart_cut"] = verify_deferred_restart(
                                records, review_candidate, seed_base, deferred_cut, reopened_cut,
                                review_receipt["retry"])
                        (base / "full-host-review.json").write_text(
                            json.dumps(review_receipt, indent=2) + "\n", encoding="utf-8")
                    query = (CROWDED_FEEDBACK_QUERY if args.crowd_recall else FEEDBACK_QUERY) if args.feedback_revision else None
                    if args.feedback_revision:
                        assert query is not None
                        before_feedback = observed_history()
                        with closing(ro(semantic_path(workspace, "knowledge", layout))) as db:
                            ((expected_result, expected_candidate),) = db.execute(
                                "SELECT id,candidate FROM ci_extended_result_v1").fetchall()
                        # Install before sending the new experience. The
                        # four-second fixture cadence can otherwise reach
                        # reasoning before the foreground observer returns.
                        with fixture.LocalOllama.lock:
                            feedback_request_start = len(fixture.LocalOllama.requests)
                            fixture.LocalOllama.compatibility_reasoning = (
                                lambda payload: feedback_choice_from_native(
                                    payload, workspace, generation, expected_candidate, query, fixture.REPLY))
                    recall_receipt = verify_foreground_recall(
                        process, log_path, workspace, expected, args.crowd_recall, query=query, layout=layout)
                    if args.feedback_revision:
                        assert recall_receipt is not None and query is not None
                        event = recall_receipt["event"]
                        candidate = recall_receipt["candidate"]
                        assert (recall_receipt["result"], candidate) == (expected_result, expected_candidate)
                        assert event not in original
                        def revised():
                            nonlocal feedback_receipt
                            feedback_receipt = feedback_delivery(workspace, generation, candidate, event, query, layout=layout)
                            return feedback_receipt is not None
                        await_condition(process, log_path, revised, timeout=args.wait_seconds, poll_interval=0.5)
                        with fixture.LocalOllama.lock:
                            fixture.LocalOllama.compatibility_reasoning = None
                        assert feedback_receipt is not None
                        trace = log_path.read_text(errors="replace")
                        assert (f"Relation feedback offer={feedback_receipt['offer']} "
                                f"endpoint={feedback_receipt['anchor']} turn={event}." in trace)
                        with fixture.LocalOllama.lock:
                            feedback_requests = fixture.LocalOllama.requests[feedback_request_start:]
                        verify_feedback_model_input(feedback_requests, feedback_receipt, candidate,
                                                    query, original[feedback_receipt["anchor"]][-2])
                        disputed_followup = verify_foreground_recall(
                            process, log_path, workspace, OBSOLETE,
                            query=DISPUTED_QUERY, disputed_receipt=recall_receipt, layout=layout)
                        assert disputed_followup is not None
                        preserve_history(before_feedback, observed_history(), "feedback-revision")
                        markers.update((query, DISPUTED_QUERY))
                        refresh_foreground(workspace, markers, cohorts)
                        final_event = disputed_followup["event"]
                        assert final_event != event and final_event in cohorts["foreground"]
                        # The exact final turn has a separate cohort so a
                        # completed aggregate cannot conceal its absence.
                        pending = {"followup": {final_event},
                                   "earlier_foreground": cohorts["foreground"] - {final_event}}
                        drain = observe_live_drain(args.wait_seconds,
                            lambda: (observed_progress(pending, trace_cohorts=("followup",)), {}),
                            lambda: process.poll() is None, interval_seconds=.5)
                        disputed_followup["drain"] = drain
                        # Preserve stage observations even when the deadline
                        # is missed and the fixture retains its failure.
                        (base / "feedback-drain.json").write_text(
                            json.dumps(disputed_followup, indent=2) + "\n", encoding="utf-8")
                        assert not drain["process_exited"] and drain["complete_at_last_sample_within_deadline"], disputed_followup
                        stage = drain["event_stages"][final_event]
                        assert stage["available_at_last_sample"] and stage["last_stages"]["acknowledged"], stage
                    else:
                        # The recall itself is an actual foreground experience.
                        # An already-drained earlier cohort cannot certify it.
                        markers.add(query or (PRESSURE_QUERY if args.crowd_recall else RECALL_QUERY))
                        refresh_foreground(workspace, markers, cohorts)
                        await_condition(process, log_path,
                            lambda: not observed_progress(cohorts)["cohorts"]["foreground"]["remaining"],
                            timeout=args.wait_seconds, poll_interval=.5)
                elif defer_review:
                    # Require the durable cut; first-process scripted choices
                    # deliberately cannot advance beyond this checkpoint.
                    def cut_ready():
                        nonlocal deferred_cut
                        deferred_cut = read_deferred_cut()
                        return deferred_cut is not None
                    await_condition(process, log_path, cut_ready, timeout=args.wait_seconds,
                                    poll_interval=.5)
                    assert process.poll() is None
                    (base / "deferred-before-restart.json").write_text(
                        json.dumps(deferred_cut, indent=2) + "\n", encoding="utf-8")
                elif args.boundary == 3 and expected == APPLIED:
                    await_condition(process, log_path, lambda: status()[2] > 0,
                                    timeout=args.wait_seconds, poll_interval=0.5)
                if phase and flags["prepared_layout"]:
                    await_condition(process, log_path, lambda: projection_quiet(workspace),
                                    timeout=args.wait_seconds, poll_interval=.5)
                stop_trial(process)
            finally:
                if args.feedback_revision or full_review:
                    with fixture.LocalOllama.lock:
                        fixture.LocalOllama.compatibility_reasoning = None
                if process.poll() is None:
                    process.kill()
                    process.wait()
                if process.stdin is not None:
                    process.stdin.close()
        phase_log = log_path.read_text(errors="replace")
        assert "[R2-3PO shut down.]" in phase_log
        scheduler_reports.append(scheduler_metrics(phase_log, True, layout))
        if common is not None:
            semantic_samples.append(semantic_snapshot(workspace, layout, physical_paths(layout),
                                                      "final" if phase else "restart"))
        preserve_history(accepted, observed_history(), f"mixed-adoption/phase-{phase}")
        if common is not None:
            stopped_conversations = native_conversation_receipt(workspace)
            stopped_rows, stopped_generation = native_snapshot(workspace)
            if stopped_generation != generation or set(stopped_rows) != set().union(*cohorts.values()):
                raise ValueError(f"mixed-adoption/phase-{phase}: stopped native cohort inventory differs")
            require_complete_archive(stopped_conversations, stopped_rows, f"mixed-adoption/phase-{phase}")
            preserve_conversation_receipt(current_conversations, stopped_conversations, f"mixed-adoption/phase-{phase}")
            stopped_native_conversations.append(stopped_conversations)
            current_conversations = stopped_conversations
            preserve_history(original_owners, native_owner_history(workspace), f"mixed-adoption/phase-{phase}")
        if not phase:
            if defer_review:
                assert read_deferred_cut() == deferred_cut
            at_restart = status()
            if common is None:
                assert at_restart[0] == PENDING, "Operation must be pending at the restart boundary"
                if args.boundary == 3 and expected == APPLIED:
                    assert at_restart[1] == 0 and at_restart[2] > 0
            else:
                # The common sealed seed already witnesses the selected
                # interrupted boundary. Faster layouts may finish before
                # the second process; do not mislabel that as pending.
                assert at_restart[0] in ((0, PENDING, expected) if full_review else (PENDING, expected))
                if at_restart[0] == APPLIED:
                    assert at_restart == (APPLIED, 1, 53)
            before_restart, _ = native_snapshot(workspace)
    rows, current_generation = native_snapshot(workspace)
    assert current_generation == generation
    assert all(rows.get(key) == value for key, value in (before_restart | original).items())
    for number, key in enumerate(sorted(cohorts["appended"])):
        assert rows[key][-2:] == (f"Mixed workload appended observation {number:08d}.", "Recorded observation.")
    with closing(ro(native)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not db.execute("PRAGMA foreign_key_check").fetchall()
    final = status()
    if args.feedback_revision:
        assert recall_receipt is not None and feedback_receipt is not None and query is not None
        assert rows[feedback_receipt["event"]][-2:] == (query, fixture.REPLY)
        assert disputed_followup is not None and rows[disputed_followup["event"]][-2:] == (DISPUTED_QUERY, fixture.REPLY)
        assert feedback_delivery(workspace, generation, recall_receipt["candidate"],
                                 feedback_receipt["event"], query, layout=layout) == feedback_receipt
    fault_receipt = None
    if expected == APPLIED:
        assert final == (APPLIED, 1, 53)
    else:
        assert final[0:2] == (OBSOLETE, 0)
        fault_receipt = verify_source_fault(
            source_before, source_basis_receipt(workspace, layout, generation, first_root), fault)
        if fault == "missing":
            assert first_root not in rows
            with closing(ro(native)) as db:
                assert not db.execute("SELECT id FROM r2_log_events WHERE id=?", (first_root,)).fetchall()
            missing = observed_progress({"missing": {first_root}}, trace_cohorts=("missing",))
            assert missing["event_stages"][first_root] is None
            assert missing["cohorts"]["missing"]["acknowledged"] == 0
            fault_receipt["current_receipt_absent"] = True
    if installed is not None:
        assert template_receipt(template_path) == installed["template"]
        preserve_native_installation(installed["native_installation_after"],
                                     native_installation_receipt(workspace), "mixed-adoption/final")
    if full_review:
        assert review_receipt is not None
    projection = projection_receipt(workspace, require_current=True) if flags["prepared_layout"] else None
    final_corpus = corpus_receipt(rows, cohorts, generation)
    assert final_corpus["unassigned"]["count"] == 0, "unexpected native conversation outside matched workload"
    with fixture.LocalOllama.lock:
        requests = list(fixture.LocalOllama.requests[model_request_start:])
    if fault == "malformed":
        # No valid-looking prefix of the malformed original utterance may
        # be rendered as authoritative historical evidence to the answer.
        verify_malformed_recall_context(requests)
        fault_receipt["malformed_context_excluded"] = True
    controls = [foreground_request(payload, payload["messages"][-1]["content"])
                for payload in requests if payload.get("messages") and
                payload["messages"][0]["content"].startswith(fixture.CONVERSATION_POLICIES)]
    assert len(controls) == len(markers) and {item["marker"] for item in controls} == markers
    return {"physical_layout": layout, "initial": initial, "pending_at_restart": at_restart, "terminal": final,
            "initial_corpus": initial_corpus, "corpus": final_corpus, "foreground_requests": controls,
            "initial_native_cohorts": {name: sorted(ids) for name, ids in initial_cohorts.items()},
            "native_cohorts": {name: sorted(ids) for name, ids in cohorts.items()},
            "post_fault_native_conversations": post_fault_conversations if common is not None else None,
            "initial_native_conversations": seeded_conversations if common is not None else None,
            "stopped_native_conversations": stopped_native_conversations,
            "native_conversations": current_conversations if common is not None else None,
            "installed_native_seed": installed,
            "overlapping_native_transactions": overlaps, "foreground_recall_verified": True,
            "foreground_recall_receipt": recall_receipt,
            "feedback_revision_receipt": feedback_receipt,
            "disputed_followup": disputed_followup, "scheduler_reports": scheduler_reports,
            "feedback_revision_scripted": args.feedback_revision,
            "full_host_review": review_receipt, "source_fault": fault_receipt,
            "semantic_backlog": semantic_report(layout, semantic_samples) if common is not None else None,
            "closed_projection": projection,
            "progress": observed_progress(cohorts)}


@contextmanager
def mixed_fixture_directory(args):
    """Keep only this disposable fixture when explicitly requested.
    Never retain a live installation or copy arbitrary host directories."""
    retained = args.output_dir is not None
    if retained:
        base = args.output_dir.absolute()
        if (not base.is_dir() or any(path.is_symlink() for path in (base, *base.parents)) or
                any(base.iterdir())):
            raise ValueError("mixed adoption output requires an empty private regular directory")
    else:
        base = Path(tempfile.mkdtemp(prefix="r2-mixed-extended-"))
    with fixture.LocalOllama.lock:
        start = len(fixture.LocalOllama.requests)
    try:
        yield base
    except BaseException as error:
        if args.keep_failure or retained:
            retained = True
            print(f"Retained failed synthetic fixture: {base}", file=sys.stderr, flush=True)
            try:
                query = PRESSURE_QUERY if args.crowd_recall else RECALL_QUERY
                queries = {query}
                if args.feedback_revision:
                    queries.update((FEEDBACK_QUERY, CROWDED_FEEDBACK_QUERY, DISPUTED_QUERY))
                with fixture.LocalOllama.lock:
                    requests = [
                        request for request in fixture.LocalOllama.requests[start:]
                        if request.get("messages") and
                        (request["messages"][-1].get("content") in queries or
                         (args.feedback_revision and request["messages"][0].get("content", "").startswith(
                             (REASONING_PREFIX, "Consider whether these two historical utterances"))))
                    ]
                report = {
                    "configuration": {**vars(args), "output_dir": str(args.output_dir) if args.output_dir else None},
                    "error_type": type(error).__name__,
                    "error": str(error),
                    "recall_requests": requests,
                    "scope": "synthetic fixture only; no live installation",
                }
                with (base / "failure.json").open("x", encoding="utf-8") as output:
                    json.dump(report, output, indent=2)
                    output.write("\n")
            except Exception as report_error:
                # A diagnostic failure must not replace the actual test
                # failure. The original logs and stores are still retained.
                print(f"Could not write failure report: {report_error}",
                      file=sys.stderr, flush=True)
        raise
    finally:
        if not retained:
            shutil.rmtree(base)


def main() -> int:
    if not __debug__:
        raise RuntimeError("mixed adoption acceptance requires Python assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--boundary", type=int, choices=(3, 4), default=3,
                        help="3: verified before publication. 4: published before acknowledgment.")
    parser.add_argument("--correct-before-publication", action="store_true")
    parser.add_argument("--feedback-revision", action="store_true",
                        help="Exercise real feedback delivery with a scripted reasoning decision and accelerated test cadence")
    parser.add_argument("--crowd-recall", action="store_true",
                        help="Require exact current adoption from beyond 12 earlier native topic matches")
    parser.add_argument("--installed-native", action="store_true",
                        help="Seed the original initialized five-owner fixture without replacing native identities")
    parser.add_argument("--output-dir", type=Path,
                        help="Existing empty private directory for successful or failed detached evidence")
    parser.add_argument("--keep-failure", action="store_true",
                        help="Retain failed disposable stores, logs and exact synthetic recall requests")
    parser.add_argument("--history", type=int, default=1024)
    parser.add_argument("--turns", type=int, default=12)
    parser.add_argument("--interval", type=float, default=.5, help="Seconds between foreground requests")
    parser.add_argument("--wait-seconds", type=int, default=360)
    args = parser.parse_args()
    if min(args.history, args.turns, args.wait_seconds) <= 0 or args.interval < 0:
        parser.error("positive sizes and timeout, and a nonnegative interval, are required")
    if args.feedback_revision and args.correct_before_publication:
        parser.error("feedback revision requires a current published adoption")
    if args.correct_before_publication and args.boundary != 3:
        parser.error("the correction case starts before destination publication")
    if args.crowd_recall and args.correct_before_publication:
        parser.error("the late-current-adoption case requires an unchanged original basis")
    with mixed_fixture_directory(args) as base:
        server, thread = fixture.serve()
        try:
            if args.crowd_recall:
                fixture.LocalOllama.compatibility_retrieval_plans = {PRESSURE_QUERY: PRESSURE_PLAN}
            if args.feedback_revision:
                fixture.LocalOllama.compatibility_retrieval_plans.update({
                    FEEDBACK_QUERY: "reported\npreference", CROWDED_FEEDBACK_QUERY: PRESSURE_PLAN,
                    DISPUTED_QUERY: "reported\npreference"})
                fixture.LocalOllama.reflection_no_action = True
            os.environ["R2_TEST_COGNITIVE"] = "1"
            binary = fixture.compile_core(base, accelerate_reflection=False,
                                          accelerate_cognitive_model=args.feedback_revision)
            result = mixed_run(base, binary, f"http://127.0.0.1:{server.server_port}", args)
        finally:
            fixture.LocalOllama.compatibility_retrieval_plans = {}
            fixture.LocalOllama.compatibility_reasoning = None
            fixture.LocalOllama.reflection_no_action = False
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
        report = {"configuration": {**vars(args), "output_dir": str(args.output_dir) if args.output_dir else None},
                  **result}
        if args.output_dir is not None:
            with (base / "mixed-adoption.json").open("x", encoding="utf-8") as stream:
                json.dump(report, stream, indent=2, allow_nan=False)
                stream.write("\n")
    print(json.dumps(report, indent=2, allow_nan=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
