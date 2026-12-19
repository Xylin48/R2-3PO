#!/usr/bin/env python3
"""Matched original-host G03/G04 acceptance, using only private archived fixtures.

A stopped real candidate installation seeds all three placements. The original
disabled core and the three enabled host routes execute identical foreground
requests; exact durable receipts, not the scripted response alone, decide
acceptance. This is neither production migration nor real-model evaluation.
"""
from __future__ import annotations

import argparse
from contextlib import closing, nullcontext
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import signal
import sqlite3
import subprocess
import sys
import tempfile

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import (
    archive, build, durable_history, native_owner_case, native_owner_history,
    native_snapshot, owner_diary_processed, owner_model_trace, owner_write_processed, preserve_history, ro, run_case,
    store_bytes, store_snapshot, migrated_history_receipt, await_condition,
)
from r2_cognitive_native_installation_receipt import (
    append_receipt, native_installation_receipt, preserve_native_installation, regular_identity,
)
from r2_cognitive_native_conversation_receipt import (
    native_conversation_receipt, preserve_conversation_receipt, require_complete_archive,
)
from r2_cognitive_restore_runtime import (
    audit, canonical_paths, sealed_source_digests, source_case,
    detached_action_qualification, verify_detached_action,
)
from r2_cognitive_restore_layout import digest
from r2_cognitive_layout_fixture import (install_layout, copy_original_action, projection_receipt,
    projection_quiet, activate_environment, physical_paths, layout_flags)
from r2_cognitive_workload_progress import progress
from r2_cognitive_projection_restart import (
    CUTS, stage_native_references, check_restart_group, restore_stopped_cut, stopped_cut_files,
)
from r2_cognitive_workload_receipts import digest as receipt_digest, foreground_request
from r2_cognitive_native_writer import append_native
from r2_cognitive_workload_scenarios import HISTORICAL, historical_sources, scenario_receipt

DRIVER = Path("tests/r2_cognitive_prepared_host_runtime.py")
DISABLED = "The original native record survives the disabled host."
FIRST = "The cedar cabinet contains the green compass."
FOLLOWUP = "What color was the compass in the cedar cabinet?"
ARCHIVE_RECALL = "Where was the Ternwick compass stored?"
AMBIGUOUS_RECALL = "What did I tell you about Ternwick?"
ROLLBACK = "What color was the compass in the original cabinet record after rollback?"


def write_json(path, record):
    with path.open("x", encoding="utf-8") as stream:
        json.dump(record, stream, indent=2, allow_nan=False)
        stream.write("\n")


def archive_turn_digest(memory, generation, event):
    """Verify the exact Life Log source, including pending versus published storage."""
    with closing(ro(memory)) as db:
        db.text_factory = bytes
        ((native_generation, *fields),) = db.execute(
            "SELECT i.generation,e.utc_time,e.local_time,e.monotonic_ms,e.session_id,"
            "e.category,e.event_type,e.summary,e.details,e.source,e.related_event_id,"
            "e.memory_saved,c.id,c.user_text,c.assistant_text,p.user_text,p.assistant_text "
            "FROM r2_log_events e CROSS JOIN r2_ci_store_identity i "
            "LEFT JOIN r2_log_conversations c ON c.event_id=e.id "
            "LEFT JOIN r2_log_pending_conversations p ON p.event_id=e.id "
            "WHERE i.id=1 AND e.id=?", (event,)).fetchall()
    assert native_generation == generation and len(fields) == 16
    # The Life Log adapter has only INTEGER and TEXT columns, with nullable joins.
    # Match the versioned field order and tags in r2_ci_revision.h.
    def u64(value):
        return (value % (1 << 64)).to_bytes(8, "big")

    digest = sha256(u64(1) + generation + u64(2) + u64(event) + u64(len(fields)))
    for field in fields:
        if field is None:
            digest.update(u64(0))
        elif type(field) is int:
            digest.update(u64(1) + u64(field))
        else:
            assert isinstance(field, bytes), type(field)
            digest.update(u64(3) + u64(len(field)) + field)
    return digest.hexdigest()


def derived_bytes(workspace):
    result = store_bytes(workspace)
    for folder in ("cognitive-prepared", "cognitive-single"):
        split = workspace / folder
        if split.is_dir():
            for path in sorted(split.iterdir()):
                if not path.is_file() or path.is_symlink():
                    raise ValueError("unexpected experimental fixture artifact")
                result[str(path.relative_to(workspace))] = digest(path)
    return result


def preserved_native(workspace, rows, generation, installation, conversations, owners, stage, *, pending_archive=None):
    current, gen = native_snapshot(workspace)
    assert gen == generation and all(current.get(key) == row for key, row in rows.items()), stage
    final_installation = native_installation_receipt(workspace)
    final_conversations = native_conversation_receipt(workspace)
    if pending_archive is None:
        require_complete_archive(final_conversations, current, stage)
    else:
        # Only the explicitly refused native publication may be pending-only.
        pending_only = {record["event_id"] for record in final_conversations["records"]
                        if record["archive_id"] is None}
        if pending_only != {pending_archive} or pending_archive in current:
            raise ValueError(f"{stage}: stopped native archive refusal inventory differs")
    preserve_native_installation(installation, final_installation, stage)
    preserve_conversation_receipt(conversations, final_conversations, stage)
    preserve_history(owners, native_owner_history(workspace), stage)
    return current, final_installation, final_conversations


def matched_request(requests, marker, policy, *, prior=None):
    """Verify an actual model boundary, not a substring in unrelated context."""
    matches = [payload for payload in requests if payload.get("messages")
               and policy in payload["messages"][0]["content"]
               and payload["messages"][-1] == {"role": "user", "content": marker}]
    assert len(matches) == 1, (marker, policy, len(matches))
    payload = matches[0]
    if prior is not None:
        dialogue = [(item["role"], item["content"]) for item in payload["messages"]
                    if item["role"] in ("user", "assistant")]
        assert dialogue[-3:] == [("user", prior), ("assistant", fixture.REPLY),
                                 ("user", marker)], (marker, policy, dialogue)
    return foreground_request(payload, marker)


def matched_archive_request(requests, marker, kind, sources):
    """Require the actual answer input to contain the selected original evidence."""
    receipt = matched_request(requests, marker, fixture.CONVERSATION_OPENING)
    answers = [payload for payload in requests if payload.get("messages")
               and fixture.CONVERSATION_OPENING in payload["messages"][0]["content"]
               and payload["messages"][-1] == {"role": "user", "content": marker}]
    scenario = scenario_receipt(answers[0]["messages"], [(kind, marker)], 0, sources, fixture.REPLY)
    if not scenario["passed"]:
        raise AssertionError((marker, "original archive evidence absent", scenario["checks"]))
    # Source IDs identify the actual fixture rows; context text alone does
    # not establish that a model attributed or understood them correctly.
    return {**receipt, "scenario": scenario}


def seed_archive_sources(workspace):
    before, generation = native_snapshot(workspace)
    ids = set(append_native(workspace, "historical", 0, len(HISTORICAL), overrides=HISTORICAL).ids)
    after, current_generation = native_snapshot(workspace)
    assert generation is not None and generation == current_generation
    assert all(after.get(event) == row for event, row in before.items())
    assert ids == set(after) - set(before) and len(ids) == len(HISTORICAL)
    return historical_sources(after, ids)


def comparable_model_controls(receipts):
    # Context hashes are retained separately; dynamic context is not an
    # input control. The same actual model and settings must be supplied.
    return {name: (item["model"], item["control_sha256"])
            for name, item in receipts.items()}


def matched_foreground(base, on, off, url, timeout, pending, original, prepared, single=False, *, sources,
                       qualification):
    recall_ids = {source["event"] for source in sources.values()}
    assert recall_ids and not (recall_ids & pending)
    common_pending = pending | recall_ids
    workspace = base / "workspace"
    original_action = qualification["filename"]
    original_action_sha256 = digest(workspace / original_action)
    action_receipts = {original_action: {"qualification": qualification,
        "identity": regular_identity(workspace / original_action, nonempty=True)}}

    def check_actions():
        for name, receipt in action_receipts.items():
            verify_detached_action(workspace, receipt["qualification"])
            assert regular_identity(workspace / name, nonempty=True) == receipt["identity"]

    check_actions()
    rows, generation, initial_installation, conversations, owners, stores, history = original
    relocated = native_installation_receipt(workspace)
    assert native_snapshot(workspace) == (rows, generation)
    assert native_conversation_receipt(workspace) == conversations
    assert native_owner_history(workspace) == owners
    assert relocated["initialized"]["sha256"] == initial_installation["initialized"]["sha256"]
    for name, owner in initial_installation["owners"].items():
        other = relocated["owners"][name]
        assert other["identity"] != owner["identity"]
        for field in ("required_table", "generation", "schema_sha256", "application_id", "user_version"):
            assert other[field] == owner[field], (name, field)
    assert store_snapshot(workspace, prepared_layout=prepared, single_layout=single) == stores
    assert durable_history(workspace, prepared_layout=prepared, single_layout=single) == history
    before = derived_bytes(workspace)
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
    run_case(off, workspace, url, DISABLED, True, False, base / "disabled.log", timeout)
    with fixture.LocalOllama.lock:
        disabled_requests = list(fixture.LocalOllama.requests)
    write_json(base / "disabled-model-requests.json", disabled_requests)
    model_receipts = {"disabled": matched_request(disabled_requests, DISABLED, fixture.CONVERSATION_OPENING)}
    assert derived_bytes(workspace) == before, "disabled host altered derived stores"
    assert digest(workspace / original_action) == original_action_sha256
    check_actions()
    disabled, _, disabled_conversations = preserved_native(workspace, rows, generation, relocated, conversations, owners, "disabled")
    new = set(disabled) - set(rows)
    assert len(new) == 1 and disabled[next(iter(new))][-2:] == (DISABLED, fixture.REPLY)
    case = native_owner_case("matched-layout")
    request, filename, content, diary = case
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
        fixture.LocalOllama.compatibility_writes = {request: (filename, content)}
        fixture.LocalOllama.compatibility_diary_entry = diary
    try:
        run_case(on, workspace, url, FIRST, True, True, base / "enabled.log", timeout, case,
                 prepared_layout=prepared, single_layout=single, pending_ids=common_pending | new,
                 owner_before_marker=True,
                 completion_predicate=(lambda: projection_quiet(workspace)) if prepared else None)
        with fixture.LocalOllama.lock:
            enabled_requests = list(fixture.LocalOllama.requests)
        write_json(base / "enabled-model-requests.json", enabled_requests)
        proposal, action_answer = owner_model_trace(case, enabled_requests)
        model_receipts["action_proposal"] = foreground_request(proposal, request)
        model_receipts["action_answer"] = foreground_request(action_answer, request)
        diary_requests = [payload for payload in enabled_requests if payload["messages"]
                          and payload["messages"][0]["content"].startswith(
                              "You are R2-3PO's private autonomous reflection process.")]
        assert len(diary_requests) == 1
        diary_request, = diary_requests
        diary_controls = {key: value for key, value in diary_request.items() if key != "messages"}
        model_receipts["diary"] = {
            "model": diary_request["model"],
            "control_sha256": receipt_digest("R2-CI-model-controls-v1", diary_controls),
            "context_sha256": receipt_digest("R2-CI-model-context-v1", diary_request["messages"]),
        }
        model_receipts["enabled"] = matched_request(enabled_requests, FIRST, fixture.CONVERSATION_OPENING)
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.compatibility_writes = {}
            fixture.LocalOllama.compatibility_diary_entry = None
            fixture.LocalOllama.requests.clear()
    interim, _, interim_conversations = preserved_native(
        workspace, disabled, generation, relocated, disabled_conversations, owners, "enabled")
    preserve_history(history, durable_history(workspace, prepared_layout=prepared, single_layout=single), "enabled")
    interim_owners = native_owner_history(workspace)
    matched_qualification = detached_action_qualification(workspace, "matched-layout")
    action_receipts[filename] = {"qualification": matched_qualification,
                                 "identity": regular_identity(workspace / filename, nonempty=True)}
    check_actions()
    # FIRST is deliberately the final archived turn, after the owner
    # action and diary. Both the retrieval planner and the answer must
    # receive that exact prior dialogue when the same placement restarts.
    run_case(on, workspace, url, FOLLOWUP, True, True, base / "restart.log", timeout,
             prepared_layout=prepared, single_layout=single, pending_ids=common_pending | new,
             completion_predicate=(lambda: projection_quiet(workspace)) if prepared else None)
    with fixture.LocalOllama.lock:
        requests = list(fixture.LocalOllama.requests)
    write_json(base / "restart-model-requests.json", requests)
    model_receipts["restart_retrieval"] = matched_request(requests, FOLLOWUP,
        "internal associative-memory retrieval planner", prior=FIRST)
    model_receipts["restart_answer"] = matched_request(requests, FOLLOWUP,
        fixture.CONVERSATION_OPENING, prior=FIRST)
    final, final_installation, final_conversations = preserved_native(
        workspace, interim, generation, relocated, interim_conversations, interim_owners, "restart")
    check_actions()
    archive_receipts = {}
    for kind, marker in (("archive_recall", ARCHIVE_RECALL), ("ambiguous_recall", AMBIGUOUS_RECALL)):
        prior = final
        prior_owners = native_owner_history(workspace)
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.requests.clear()
        run_case(on, workspace, url, marker, True, True, base / (kind + ".log"), timeout,
                 prepared_layout=prepared, single_layout=single,
                 pending_ids=common_pending | (set(prior) - set(rows)),
                 completion_predicate=(lambda: projection_quiet(workspace)) if prepared else None)
        with fixture.LocalOllama.lock:
            requests = list(fixture.LocalOllama.requests)
        write_json(base / (kind + "-model-requests.json"), requests)
        archive_receipts[kind] = matched_archive_request(requests, marker, kind, sources)
        model_receipts[kind] = archive_receipts[kind]
        final, final_installation, final_conversations = preserved_native(
            workspace, prior, generation, relocated, final_conversations, prior_owners, kind)
        events = set(final) - set(prior)
        assert len(events) == 1 and final[next(iter(events))][-2:] == (marker, fixture.REPLY)
        check_actions()
    assert store_snapshot(workspace, prepared_layout=prepared, single_layout=single) == stores
    preserve_history(history, durable_history(workspace, prepared_layout=prepared, single_layout=single), "restart")
    actual = [final[key][-2:] for key in sorted(set(final) - set(rows))]
    expected = [(text, fixture.REPLY) for text in (DISABLED, request, FIRST, FOLLOWUP, ARCHIVE_RECALL, AMBIGUOUS_RECALL)]
    assert actual == expected, actual
    assert owner_write_processed(workspace, case) and owner_diary_processed(workspace, case)
    assert digest(workspace / original_action) == original_action_sha256
    cohorts = {"pending": common_pending | new, "new_foreground": (set(final) - set(rows)) - new}
    obs = progress(workspace, cohorts, trace_cohorts=tuple(cohorts),
                   prepared_layout=prepared, single_layout=single)
    assert all(not cohort["remaining"] for cohort in obs["cohorts"].values())
    index = workspace / ("cognitive-single/roles.db" if single else "cognitive-prepared/episodic.db" if prepared else "cognitive-index.db")
    with closing(ro(index)) as db:
        distinct = db.execute(
            "SELECT r.native_id,e.id FROM ci_episode e JOIN ci_ref r ON r.id=e.anchor_ref "
            "WHERE r.generation=? AND r.owner=2 AND r.native_id IN (?,?) ORDER BY r.native_id",
            (generation, *sorted(pending))).fetchall()
    assert len(distinct) == 2 and {r[0] for r in distinct} == pending and len({r[1] for r in distinct}) == 2
    prepared_metrics = []
    if prepared or single:
        metric_label = "[R2 Single Scheduler]" if single else "[R2 Prepared Scheduler]"
        for name in ("enabled.log", "restart.log", "archive_recall.log", "ambiguous_recall.log"):
            lines = [line for line in (base / name).read_text(errors="replace").splitlines()
                     if metric_label in line]
            assert len(lines) == 1, (name, lines)
            fields = {key: int(value) for key, value in re.findall(r"(\w+)=(\d+)", lines[0])}
            assert fields["units"] > 0
            prepared_metrics.append(fields)
        assert sum(m["foreground_reads"] for m in prepared_metrics) > 0, "experimental foreground route never visited"
    return {"native_installation": final_installation, "native_conversations": final_conversations,
            "ordered_new_turns": actual, "pending_receipts": obs, "distinct_duplicate_episodes": distinct,
            "model_receipts": model_receipts,
            "original_action_sha256": original_action_sha256,
            "action_receipts": action_receipts,
            "common_pending_stages": {event: obs["event_stages"][event] for event in sorted(common_pending)},
            "archive_source_receipts": {kind: item["scenario"]["native_sources"] for kind, item in archive_receipts.items()},
            "disabled_preserved_derived_bytes": True, "prepared_metrics": prepared_metrics,
            "projection": projection_receipt(workspace, require_current=True) if prepared else None}


def rollback_original(base, candidate, current, detached, manifest, original, pending, url, sanitize, timeout, *,
                      recall_ids, action_receipts):
    """Independent original-placement rollback from one retained derived cut.

    Native authority is the stopped experimental host's current native set.
    The original three derived roles come together from the verified saved
    cut, never a mixture of old index and newer workspace/queue. This fixture
    does not publish a live rollback or claim preservation of newer alternate
    derived-only decisions in the old cut. The experimental owner remains
    available unchanged.
    """
    if audit.verify_snapshot_manifest(detached) != manifest:
        raise ValueError("original rollback cut changed")
    initial_rows, generation, _, _, _, initial_stores, initial_history = original
    rows, current_generation = native_snapshot(current)
    assert generation == current_generation
    assert all(rows.get(key) == row for key, row in initial_rows.items())
    added = set(rows) - set(initial_rows)
    assert added
    installation = native_installation_receipt(current)
    conversations = native_conversation_receipt(current)
    owners = native_owner_history(current)
    current_derived = derived_bytes(current)
    native_paths = {name: (current / name if name.startswith("Devices/") else current / "R2" / name)
                    for name in manifest["present"] if name not in audit.COGNITIVE_DATABASES}
    current_native_bytes = {name: digest(path) for name, path in native_paths.items()}
    original_action = native_owner_case("detached-restore")[1]
    matched_action = native_owner_case("matched-layout")[1]
    assert set(action_receipts) == {original_action, matched_action}
    action_digests = {name: digest(current / name) for name in action_receipts}

    def check_actions(root, identities):
        for name, receipt in action_receipts.items():
            verify_detached_action(root, receipt["qualification"])
            assert regular_identity(root / name, nonempty=True) == identities[name]

    source_action_ids = {name: receipt["identity"] for name, receipt in action_receipts.items()}
    check_actions(current, source_action_ids)
    base.mkdir()
    binary = build(candidate, base, "original-rollback", True, sanitize)
    sealed, restored = base / "sealed", base / "restored"
    audit.create_snapshot_set(current / "R2", sealed,
        gameboy_root=current / "Devices/GameBoyAdvance",
        cognitive_paths={name: detached / name for name in audit.COGNITIVE_DATABASES})
    rollback_seal = audit.verify_snapshot_manifest(sealed)
    assert rollback_seal["status"] == "verified" and rollback_seal["cognitive_configured"]
    receipt = audit.restore_snapshot_set(sealed, restored)
    assert receipt["status"] == "restored" and not receipt["activated"]
    assert receipt["cognitive_handoffs"]["status"] == "checked"
    assert audit.verify_snapshot_manifest(restored) == rollback_seal
    workspace = base / "workspace"
    install_layout(restored, workspace, rollback_seal, "three-file", base)
    for name in action_digests:
        copy_original_action(current, workspace, name)
    restored_action_ids = {name: regular_identity(workspace / name, nonempty=True) for name in action_digests}
    assert all(restored_action_ids[name] != source_action_ids[name] for name in action_digests)
    check_actions(workspace, restored_action_ids)
    assert native_snapshot(workspace) == (rows, generation)
    assert native_conversation_receipt(workspace) == conversations
    assert native_owner_history(workspace) == owners
    relocated = native_installation_receipt(workspace)
    assert relocated["initialized"]["sha256"] == installation["initialized"]["sha256"]
    for name, owner in installation["owners"].items():
        other = relocated["owners"][name]
        assert other["identity"] != owner["identity"]
        for field in ("required_table", "generation", "schema_sha256", "application_id", "user_version"):
            assert other[field] == owner[field], (name, field)
    assert store_snapshot(workspace) == initial_stores
    assert durable_history(workspace) == initial_history
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
    run_case(binary, workspace, url, ROLLBACK, True, True, base / "rollback.log", timeout,
             pending_ids=pending | added | recall_ids)
    with fixture.LocalOllama.lock:
        requests = list(fixture.LocalOllama.requests)
    write_json(base / "rollback-model-requests.json", requests)
    model = {"retrieval": matched_request(requests, ROLLBACK,
             "internal associative-memory retrieval planner", prior=AMBIGUOUS_RECALL),
             "answer": matched_request(requests, ROLLBACK, fixture.CONVERSATION_OPENING, prior=AMBIGUOUS_RECALL)}
    final, final_installation, final_conversations = preserved_native(
        workspace, rows, generation, relocated, conversations, owners, "original rollback")
    new = set(final) - set(rows)
    assert len(new) == 1 and final[next(iter(new))][-2:] == (ROLLBACK, fixture.REPLY)
    history = durable_history(workspace)
    preserve_history(initial_history, history, "original rollback")
    assert store_snapshot(workspace) == initial_stores
    recovered = migrated_history_receipt(workspace, added | recall_ids, pending, generation, history)
    assert all(digest(workspace / name) == value for name, value in action_digests.items())
    check_actions(workspace, restored_action_ids)
    assert native_snapshot(current) == (rows, generation)
    # Diagnostic sidecar observations are not durable installation identity.
    current_installation = native_installation_receipt(current)
    preserve_native_installation(installation, current_installation, "rollback source")
    assert current_installation["initialized"] == installation["initialized"]
    for name, owner in installation["owners"].items():
        assert all(current_installation["owners"][name][field] == value
                   for field, value in owner.items() if not field.startswith("sidecars_"))
    assert {name: digest(path) for name, path in native_paths.items()} == current_native_bytes
    assert native_conversation_receipt(current) == conversations
    assert native_owner_history(current) == owners
    assert derived_bytes(current) == current_derived
    assert all(digest(current / name) == value for name, value in action_digests.items())
    check_actions(current, source_action_ids)
    assert audit.verify_snapshot_manifest(detached) == manifest
    assert audit.verify_snapshot_manifest(sealed) == audit.verify_snapshot_manifest(restored) == rollback_seal
    result = {"scope": "independent original-placement rollback from retained derived cut and current native authority",
              "original_cut": manifest["manifest_sha256"], "rollback_seal": rollback_seal,
              "restore_receipt": receipt, "binary_sha256": digest(binary),
              "native_installation": final_installation, "native_conversations": final_conversations,
              "recovered_history": recovered, "model_receipts": model,
              "action_receipts": action_receipts, "restored_action_identities": restored_action_ids,
              "experimental_source_unchanged": True}
    write_json(base / "acceptance.json", result)
    return result


def projection_restart(base, candidate, detached, manifest, original, pending, source_workspace,
                       url, sanitize, timeout, cut, *, recall_ids):
    """Exercise a restored incomplete projection through the actual prepared host."""
    base.mkdir()
    staging = base / "staging"
    staging.mkdir()
    saved = staging / "workspace"
    install_layout(detached, saved, manifest, "four-file", staging)
    qualification = detached_action_qualification(source_workspace)
    action = qualification["filename"]
    source_action_identity = regular_identity(source_workspace / action, nonempty=True)
    copy_original_action(source_workspace, saved, action)
    verify_detached_action(saved, qualification)
    rows, generation, installation, conversations, owners, stores, history = original
    assert native_snapshot(saved) == (rows, generation)
    assert native_conversation_receipt(saved) == conversations
    assert native_owner_history(saved) == owners
    assert pending <= set(rows) and len(pending) == 2
    assert len({rows[event][-2:] for event in pending}) == 1
    saved_installation = native_installation_receipt(saved)
    expected = stage_native_references(saved, generation, pending, cut)
    write_json(base / "interrupted-group.json", expected)
    # Compile before restoration; the original fixture compiler owns its
    # private workspace path, which must still be absent here.
    on = build(candidate, base, "prepared-restart", True, sanitize, prepared_layout=True)
    target = base / "workspace"
    saved_identities = {name: regular_identity(saved / name) for name in
                        stopped_cut_files(saved, manifest["present"], action)}
    saved_bytes = restore_stopped_cut(saved, target, manifest["present"], action)
    relocated_identities = {name: regular_identity(target / name) for name in saved_bytes}
    assert all(relocated_identities[name] != saved_identities[name] for name in saved_bytes)
    verify_detached_action(target, qualification)
    relocated = native_installation_receipt(target)
    assert relocated["initialized"]["sha256"] == saved_installation["initialized"]["sha256"]
    for name, owner in saved_installation["owners"].items():
        other = relocated["owners"][name]
        assert other["identity"] != owner["identity"]
        for field in ("required_table", "generation", "schema_sha256", "application_id", "user_version"):
            assert other[field] == owner[field]
    assert native_snapshot(target) == (rows, generation)
    assert native_conversation_receipt(target) == conversations
    assert native_owner_history(target) == owners
    assert durable_history(target, prepared_layout=True) == history
    assert store_snapshot(target, prepared_layout=True) == stores
    before = check_restart_group(target, expected, recovered=False)
    marker = "Native conversation following restored projection " + cut
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
    run_case(on, target, url, marker, True, True, base / "restart.log", timeout,
             prepared_layout=True, pending_ids=pending | recall_ids,
             completion_predicate=lambda: projection_quiet(target))
    with fixture.LocalOllama.lock:
        requests = list(fixture.LocalOllama.requests)
    write_json(base / "restart-model-requests.json", requests)
    model_receipt = matched_request(requests, marker, fixture.CONVERSATION_OPENING)
    final, final_installation, final_conversations = preserved_native(
        target, rows, generation, relocated, conversations, owners, cut)
    new = set(final) - set(rows)
    assert len(new) == 1 and final[next(iter(new))][-2:] == (marker, fixture.REPLY)
    after = check_restart_group(target, expected, recovered=True)
    actual_history = durable_history(target, prepared_layout=True)
    preserve_history(history, actual_history, cut)
    assert store_snapshot(target, prepared_layout=True) == stores
    obs = progress(target, {"pending": pending | recall_ids, "resumed": new},
                   trace_cohorts=("pending", "resumed"), prepared_layout=True)
    assert all(not cohort["remaining"] for cohort in obs["cohorts"].values())
    # Require the restored canonical references to remain the anchors of
    # their exact independently acknowledged native conversation episodes.
    for event, ref in expected["references"].items():
        stage = obs["event_stages"][event]
        assert stage and stage["admitted"] and stage["published"] and stage["acknowledged"]
        key = (generation, 2, event, stage["revision"], bytes.fromhex(stage["digest"]), 1)
        receipts = [row for row in actual_history["turn_anchors"] if row[:6] == key]
        assert len(receipts) == 1 and receipts[0][7] == ref
    assert digest(target / action) == digest(source_workspace / action) == saved_bytes[action]
    assert regular_identity(target / action, nonempty=True) == relocated_identities[action]
    assert regular_identity(source_workspace / action, nonempty=True) == source_action_identity
    assert {name: regular_identity(saved / name) for name in saved_bytes} == saved_identities
    verify_detached_action(source_workspace, qualification)
    verify_detached_action(target, qualification)
    assert stopped_cut_files(saved, manifest["present"], action) == saved_bytes
    assert audit.verify_snapshot_manifest(detached) == manifest
    result = {"scope": "actual prepared-host recovery of private protocol-staged cut",
              "group": expected, "initial_projection": before, "final_projection": after,
              "saved_cut_sha256": saved_bytes, "binary_sha256": digest(on),
              "saved_cut_identities": saved_identities, "relocated_cut_identities": relocated_identities,
              "qualifying_native_receipt": qualification,
              "native_installation": final_installation, "native_conversations": final_conversations,
              "model_receipt": model_receipt,
              "pending_receipts": obs, "saved_source_unchanged": True}
    write_json(base / "acceptance.json", result)
    return result


def native_capacity_case(base, candidate, sanitize):
    """Run the original Life Log against its own actual SQLite page ceiling."""
    base.mkdir()
    home = base / "R2"
    home.mkdir()
    binary = base / "capacity"
    macros = [f'-DR2_ROOT="{base}"', f'-DR2_HOME="{home}"',
              f'-DR2_WORKSPACE="{base}"',
              f'-DR2_DIARY_DATABASE="{home / "r2_memory.db"}"',
              f'-DR2_DIARY_DIR="{base / "R2_Diary"}"']
    flags = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"] if sanitize else []
    command = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1",
               "-ffunction-sections", "-fdata-sections", *flags, "-I", str(candidate), *macros,
               str(candidate / "tests/log_conversation_capacity_runtime.c"), str(candidate / "Log.c"),
               "-Wl,--gc-sections", "-Wl,--wrap=sqlite3_open_v2",
               "-Wl,--wrap=sqlite3_step", "-Wl,--wrap=sqlite3_exec",
               "-o", str(binary), "-lsqlite3", "-lcrypto", "-lm", "-pthread"]
    write_json(base / "compile-command.json", command)
    with (base / "compile.log").open("x", encoding="utf-8") as log:
        subprocess.run(command, cwd=candidate, check=True, timeout=180, stdout=log, stderr=subprocess.STDOUT)
    with (base / "capacity.log").open("x", encoding="utf-8") as log:
        subprocess.run([str(binary)], cwd=base, check=True, timeout=60, stdout=log, stderr=subprocess.STDOUT)
    lines = (base / "capacity.log").read_text(encoding="utf-8").splitlines()
    matches = [line for line in lines if line.startswith("NATIVE CAPACITY ")]
    assert len(matches) == 1, lines
    fields = dict(word.split("=", 1) for word in matches[0].split()[2:])
    receipt = {key: int(value) for key, value in fields.items()}
    boundaries = ("event_full", "pending_full", "learning_full", "self_report_full", "archive_full")
    assert set(receipt) == {"sqlite_full", "before", "accepted", "after", *boundaries}
    assert receipt["sqlite_full"] == len(boundaries)
    assert all(receipt[key] == 1 for key in boundaries)
    assert 0 < receipt["before"] < receipt["accepted"] < receipt["after"]
    return {"binary_sha256": digest(binary), "receipt": receipt,
            "scope": "original Life Log generated-turn owner, actual event, pending, learning and self-report acceptance refusal; "
                     "postcommit archive refusal preserves accepted turn and exact intents; no host disk filling"}


def failed_archive_and_interrupted_host(base, candidate, detached, manifest, original,
                                       source_workspace, url, sanitize, timeout, layout):
    """G09 original host: actual native write refusal and forced restart.

    Private triggers distinguish a refused native acceptance transaction
    from a refused archive publication after acceptance. The next process
    must publish the same pending native event before it is interrupted
    after a further durable turn while a cooperating
    test connection holds the derived queue write lock. No live robot,
    host disk filling, fabricated source row or direct derived ACK.
    """
    base.mkdir()
    flags = layout_flags(layout)
    binary = build(candidate, base, "fault-host", True, sanitize, **flags)
    workspace = base / "workspace"
    install_layout(detached, workspace, manifest, layout, base)
    qualification = detached_action_qualification(source_workspace)
    action = qualification["filename"]
    source_action_id = regular_identity(source_workspace / action, nonempty=True)
    copy_original_action(source_workspace, workspace, action)
    action_id = regular_identity(workspace / action, nonempty=True)
    assert action_id != source_action_id
    action_sha = digest(workspace / action)

    def check_action():
        verify_detached_action(workspace, qualification)
        assert regular_identity(workspace / action, nonempty=True) == action_id

    check_action()
    rows, generation, _, conversations, owners, stores, history = original
    installed = native_installation_receipt(workspace)
    assert native_snapshot(workspace) == (rows, generation)
    assert native_conversation_receipt(workspace) == conversations
    assert native_owner_history(workspace) == owners
    assert store_snapshot(workspace, **flags) == stores
    assert durable_history(workspace, **flags) == history
    memory = workspace / "R2/r2_memory.db"
    previous = os.environ.get("R2_TEST_COGNITIVE")
    try:
        os.environ["R2_TEST_COGNITIVE"] = "1"
        env = activate_environment(fixture.runtime_environment(workspace, url, 8192), layout)
    finally:
        if previous is None:
            os.environ.pop("R2_TEST_COGNITIVE", None)
        else:
            os.environ["R2_TEST_COGNITIVE"] = previous

    def log_text(path):
        return path.read_text(encoding="utf-8", errors="replace")

    def send(process, text):
        assert process.stdin is not None and process.poll() is None
        process.stdin.write("talk " + text + "\n")
        process.stdin.flush()

    def stop(process):
        assert process.stdin is not None and process.poll() is None
        process.stdin.write("exit\n")
        process.stdin.flush()
        assert process.wait(timeout=30) == 0

    def launch(log):
        with log.open("x", encoding="utf-8") as stream:
            return subprocess.Popen([str(binary)], cwd=workspace, env=env, text=True,
                                    stdin=subprocess.PIPE, stdout=stream, stderr=subprocess.STDOUT)

    def close(process):
        if process.poll() is None:
            process.kill()
            process.wait(timeout=30)
        if process.stdin is not None:
            process.stdin.close()

    def require_online(process, log):
        await_condition(process, log, lambda: "R2-3PO ONLINE" in log_text(log))
        assert "Recurrent storage coordinator attached" in log_text(log)
        assert "Derived store preparation failed" not in log_text(log)

    failed = "Phase G fixture native acceptance transaction refusal"
    archive_pending = "Phase G fixture accepted turn with refused archive publication"
    interrupted = "Phase G fixture durable native turn before interrupted delivery"
    recovered = "Phase G fixture successful native turn after forced restart"
    trigger = "r2_phase_g_fixture_acceptance_refusal"
    archive_trigger = "r2_phase_g_fixture_archive_refusal"

    def accepted_pending():
        with closing(ro(memory)) as db:
            db.execute("BEGIN")
            pending = db.execute(
                "SELECT e.id,e.category,e.event_type,e.source,p.user_text,p.assistant_text "
                "FROM r2_log_pending_conversations p JOIN r2_log_events e ON e.id=p.event_id "
                "WHERE p.user_text=?", (archive_pending,)).fetchall()
            assert len(pending) <= 1
            if not pending:
                return None
            event, *values = pending[0]
            assert event not in rows and tuple(values) == (
                "conversation", "conversation_turn", "r2_talk", archive_pending, fixture.REPLY)
            assert not db.execute("SELECT id FROM r2_log_conversations WHERE event_id=?", (event,)).fetchall()
            return event, tuple(values)

    with closing(sqlite3.connect(memory)) as db, db:
        before_events = db.execute(
            "SELECT id FROM r2_log_events WHERE event_type='conversation_turn' ORDER BY id").fetchall()
        literal = db.execute("SELECT quote(?)", (failed,)).fetchone()[0]
        db.execute("CREATE TRIGGER " + trigger + " BEFORE INSERT ON r2_log_pending_conversations "
                   "WHEN NEW.user_text=" + literal +
                   " BEGIN SELECT RAISE(ABORT,'Phase G private native acceptance refusal'); END")
        literal = db.execute("SELECT quote(?)", (archive_pending,)).fetchone()[0]
        db.execute("CREATE TRIGGER " + archive_trigger + " BEFORE INSERT ON r2_log_conversations "
                   "WHEN NEW.user_text=" + literal +
                   " BEGIN SELECT RAISE(ABORT,'Phase G private archive publication refusal'); END")
    failure_log = base / "native-acceptance-refusal.log"
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
    process = None
    try:
        process = launch(failure_log)
        require_online(process, failure_log)
        send(process, failed)
        await_condition(process, failure_log, lambda: (
            "[R2 Runtime] This exchange could not be saved to the Life Log." in log_text(failure_log)), timeout)
        assert re.search(r"\[R2 Turn Timing\] life_log_event=(?:-\d+|0) archive_ms=\d+ generated_reply=1",
                         log_text(failure_log))
        assert native_snapshot(workspace) == (rows, generation)
        send(process, archive_pending)
        await_condition(process, failure_log, accepted_pending, timeout, poll_interval=.1)
        archive_event, archive_row = accepted_pending()
        await_condition(process, failure_log, lambda: (
            f"Conversation archive remains pending for event #{archive_event}." in log_text(failure_log)
            and re.search(rf"\[R2 Turn Timing\] life_log_event={archive_event} archive_ms=\d+ generated_reply=1",
                          log_text(failure_log))), timeout)
        stop(process)
        assert "[R2-3PO shut down.]" in log_text(failure_log)
    finally:
        if process is not None:
            close(process)
        with closing(sqlite3.connect(memory)) as db, db:
            db.execute("DROP TRIGGER " + trigger)
            db.execute("DROP TRIGGER " + archive_trigger)
    with fixture.LocalOllama.lock:
        failed_requests = list(fixture.LocalOllama.requests)
        fixture.LocalOllama.requests.clear()
    failed_request = matched_request(failed_requests, failed, fixture.CONVERSATION_OPENING)
    archive_request = matched_request(failed_requests, archive_pending, fixture.CONVERSATION_OPENING)
    write_json(base / "failed-model-requests.json", failed_requests)
    assert native_snapshot(workspace) == (rows, generation)
    with closing(ro(memory)) as db:
        assert db.execute("SELECT id FROM r2_log_events WHERE event_type='conversation_turn' ORDER BY id").fetchall() == before_events + [(archive_event,)]
        assert db.execute("SELECT count(*) FROM r2_log_pending_conversations WHERE user_text=?",
                          (failed,)).fetchone() == (0,)
    assert accepted_pending() == (archive_event, archive_row)
    _, installed, conversations = preserved_native(
        workspace, rows, generation, installed, conversations, owners, "native-archive-refusal",
        pending_archive=archive_event)
    pending_conversations = conversations
    pending_record = next(item for item in pending_conversations["records"] if item["event_id"] == archive_event)
    assert pending_record["pending"] and pending_record["archive_id"] is None
    pending_digest = archive_turn_digest(memory, generation, archive_event)
    check_action()
    assert store_snapshot(workspace, **flags) == stores
    preserve_history(history, durable_history(workspace, **flags), "native-archive-refusal")

    # Use the actual physical queue owner (the merged database in the
    # one-file case). This lock makes a new ACK impossible until the
    # independently launched process has been killed and the lock released.
    physical = physical_paths(layout)
    queue_path = workspace / physical["combined" if flags["single_layout"] else "queue"]
    crash_log = base / "interrupted.log"
    process = launch(crash_log)
    locked = None
    try:
        require_online(process, crash_log)

        def published_archive():
            current, gen = native_snapshot(workspace)
            assert gen == generation and all(current.get(key) == value for key, value in rows.items())
            if archive_event not in current:
                return None
            assert current == {**rows, archive_event: archive_row}
            receipt = native_conversation_receipt(workspace)
            preserve_conversation_receipt(pending_conversations, receipt, "archive-publication-restart")
            record = next(item for item in receipt["records"] if item["event_id"] == archive_event)
            return receipt if not record["pending"] and record["archive_id"] is not None else None

        await_condition(process, crash_log, published_archive, timeout, poll_interval=.1)
        published_conversations = published_archive()
        assert published_conversations is not None
        archive_record = next(item for item in published_conversations["records"] if item["event_id"] == archive_event)
        published_digest = archive_turn_digest(memory, generation, archive_event)
        assert published_digest != pending_digest
        rows = {**rows, archive_event: archive_row}
        conversations = published_conversations
        # Observe normal archive recovery before the separate queue fault.
        await_condition(process, crash_log, lambda: not progress(
            workspace, {"archive": {archive_event}}, **flags)["cohorts"]["archive"]["remaining"],
            timeout, poll_interval=.5)
        archive_progress = progress(workspace, {"archive": {archive_event}}, trace_cohorts=("archive",), **flags)
        assert not archive_progress["cohorts"]["archive"]["remaining"]
        archive_stage = archive_progress["event_stages"][archive_event]
        assert archive_stage and archive_stage["admitted"] and archive_stage["published"] and archive_stage["acknowledged"]
        assert archive_stage["digest"] in (pending_digest, published_digest), archive_stage
        archive_key = (generation, 2, archive_event, archive_stage["revision"], bytes.fromhex(archive_stage["digest"]), 1)
        archive_history = durable_history(workspace, **flags)
        archive_anchors = [row for row in archive_history["turn_anchors"] if row[:6] == archive_key]
        assert len(archive_anchors) == 1
        archive_anchor = archive_anchors[0]
        locked = sqlite3.connect(queue_path, timeout=min(30, timeout), isolation_level=None)
        locked.execute("BEGIN IMMEDIATE")
        assert locked.in_transaction
        send(process, interrupted)

        def archived():
            current, gen = native_snapshot(workspace)
            assert gen == generation and all(current.get(key) == row for key, row in rows.items())
            added = set(current) - set(rows)
            assert len(added) <= 1
            if not added:
                return None
            event = next(iter(added))
            assert current[event][-2:] == (interrupted, fixture.REPLY)
            return event, current

        await_condition(process, crash_log, archived, timeout, poll_interval=.1)
        event, interrupted_rows = archived()
        pending = progress(workspace, {"interrupted": {event}},
                           trace_cohorts=("interrupted",), **flags)
        assert pending["cohorts"]["interrupted"]["remaining"] == 1
        process.kill()
        assert process.wait(timeout=30) == -signal.SIGKILL
        # The write lock was never committed; release it only after the
        # selected private process has definitely terminated.
        assert locked.in_transaction
    finally:
        close(process)
        if locked is not None:
            try:
                if locked.in_transaction:
                    locked.rollback()
            finally:
                locked.close()
    assert native_snapshot(workspace) == (interrupted_rows, generation)
    stopped_rows, installed, conversations = preserved_native(
        workspace, interrupted_rows, generation, installed, conversations,
        owners, "forced-shutdown")
    check_action()
    before_history = durable_history(workspace, **flags)
    preserve_history(history, before_history, "forced-shutdown")
    assert archive_anchor in before_history["turn_anchors"]
    stopped_progress = progress(workspace, {"interrupted": {event}, "archive": {archive_event}},
                                trace_cohorts=("interrupted", "archive"), **flags)
    assert stopped_progress["cohorts"]["interrupted"]["remaining"] == 1
    stopped_archive = stopped_progress["event_stages"][archive_event]
    assert stopped_archive and stopped_archive["digest"] in (archive_stage["digest"], published_digest)
    with fixture.LocalOllama.lock:
        interrupted_requests = list(fixture.LocalOllama.requests)
        fixture.LocalOllama.requests.clear()
    write_json(base / "interrupted-model-requests.json", interrupted_requests)
    interrupted_request = matched_request(interrupted_requests, interrupted, fixture.CONVERSATION_OPENING)
    run_case(binary, workspace, url, recovered, True, True, base / "recovered.log", timeout,
             **flags, pending_ids=set(stopped_rows),
             completion_predicate=(lambda: projection_quiet(workspace)) if flags["prepared_layout"] else None)
    with fixture.LocalOllama.lock:
        recovery_requests = list(fixture.LocalOllama.requests)
    write_json(base / "recovered-model-requests.json", recovery_requests)
    recovery_model = {
        "retrieval": matched_request(recovery_requests, recovered,
            "internal associative-memory retrieval planner", prior=interrupted),
        "answer": matched_request(recovery_requests, recovered, fixture.CONVERSATION_OPENING, prior=interrupted),
    }
    final, installation, final_conversations = preserved_native(
        workspace, stopped_rows, generation, installed, conversations, owners, "forced-restart")
    added = set(final) - set(stopped_rows)
    assert len(added) == 1 and final[next(iter(added))][-2:] == (recovered, fixture.REPLY)
    assert not any(row[-2] == failed for row in final.values())
    assert store_snapshot(workspace, **flags) == stores
    final_history = durable_history(workspace, **flags)
    preserve_history(before_history, final_history, "forced-restart")
    final_progress = progress(workspace, {"interrupted": {event}, "archive": {archive_event}, "all": set(final)},
                              trace_cohorts=("interrupted", "archive"), **flags)
    assert all(not cohort["remaining"] for cohort in final_progress["cohorts"].values())
    final_archive = final_progress["event_stages"][archive_event]
    assert final_archive and final_archive["admitted"] and final_archive["published"] and final_archive["acknowledged"]
    assert archive_turn_digest(memory, generation, archive_event) == published_digest
    prior_revision = archive_stage["revision"]
    if final_archive["digest"] == archive_stage["digest"]:
        assert final_archive == archive_stage
    else:
        # A later source observation can replace the pending snapshot with
        # the published archive. It must retain the original episode/anchor.
        assert archive_stage["digest"] == pending_digest and final_archive["digest"] == published_digest
        assert final_archive["revision"] == prior_revision + 1
    if stopped_archive["digest"] == published_digest:
        assert final_archive["digest"] == published_digest
    final_archive_key = (generation, 2, archive_event, final_archive["revision"], bytes.fromhex(final_archive["digest"]), 1)
    archive_receipts = {row for row in final_history["turn_anchors"] if row[:3] == archive_key[:3]}
    final_anchor = (*final_archive_key, *archive_anchor[6:])
    assert {archive_anchor, final_anchor} <= archive_receipts
    permitted_receipts = {final_anchor}
    if final_archive["digest"] == published_digest and final_archive["revision"] > 1:
        permitted_receipts.add((*archive_key[:3], final_archive["revision"] - 1,
                                bytes.fromhex(pending_digest), *archive_anchor[5:]))
    assert archive_receipts <= permitted_receipts
    stage = final_progress["event_stages"][event]
    assert stage and stage["admitted"] and stage["published"] and stage["acknowledged"]
    expected = (generation, 2, event, stage["revision"], bytes.fromhex(stage["digest"]), 1)
    receipts = [row for row in final_history["turn_anchors"] if row[:6] == expected]
    assert len(receipts) == 1
    assert digest(workspace / action) == digest(source_workspace / action) == action_sha
    check_action()
    verify_detached_action(source_workspace, qualification)
    assert regular_identity(source_workspace / action, nonempty=True) == source_action_id
    assert audit.verify_snapshot_manifest(detached) == manifest
    result = {"layout": layout, "binary_sha256": digest(binary),
              "failed_archive": {"marker": failed, "model_request": failed_request,
                                 "native_turn_created": False, "storage_notice_observed": True},
              "archive_publication_refusal": {"marker": archive_pending, "model_request": archive_request,
                  "native_event": archive_event, "pending_record": pending_record,
                  "published_record": archive_record, "published_progress": archive_progress,
                  "pending_source_digest": pending_digest, "published_source_digest": published_digest,
                  "final_stage": final_archive,
                  "published_episode": archive_anchor[6], "published_reference": archive_anchor[7]},
              "qualifying_native_receipt": qualification, "action_identity": action_id,
              "interrupted_native_event": event, "exit_status": -signal.SIGKILL,
              "interrupted_model_request": interrupted_request, "recovered_model_requests": recovery_model,
              "before_termination": pending, "stopped_pending": stopped_progress,
              "recovered": final_progress, "episode": receipts[0][6],
              "native_installation": installation, "native_conversations": final_conversations,
              "projection": projection_receipt(workspace, require_current=True, verify_current_rows=True)
                            if flags["prepared_layout"] else None,
              "scope": "private actual SQLite native acceptance refusal and queue lock/forced process exit; not physical power-loss or ENOSPC"}
    write_json(base / "acceptance.json", result)
    return result


def exercise(base, candidate, url, sanitize, timeout):
    source_base = base / "source"
    source_base.mkdir()
    source_binary = build(candidate, source_base, "source-on", True, sanitize)
    pending = source_case(source_binary, source_base, url, timeout)
    workspace = source_base / "workspace"
    sources = seed_archive_sources(workspace)
    recall_ids = {source["event"] for source in sources.values()}
    assert not (recall_ids & pending)
    rows, generation = native_snapshot(workspace)
    original = (rows, generation, native_installation_receipt(workspace),
                native_conversation_receipt(workspace), native_owner_history(workspace),
                store_snapshot(workspace), durable_history(workspace))
    original_bytes = sealed_source_digests(workspace)
    qualification = detached_action_qualification(workspace)
    original_action = qualification["filename"]
    original_action_sha256 = digest(workspace / original_action)
    source_action_identity = regular_identity(workspace / original_action, nonempty=True)
    action_model_trace = owner_model_trace(native_owner_case("detached-restore"))
    sealed, detached = base / "sealed", base / "detached"
    audit.create_snapshot_set(workspace / "R2", sealed,
                              gameboy_root=workspace / "Devices/GameBoyAdvance",
                              cognitive_paths=canonical_paths(workspace))
    manifest = audit.verify_snapshot_manifest(sealed)
    assert manifest["status"] == "verified", manifest
    restored = audit.restore_snapshot_set(sealed, detached)
    assert restored["status"] == "restored" and not restored["activated"], restored
    assert restored["cognitive_handoffs"]["status"] == "checked", restored
    assert audit.verify_snapshot_manifest(detached) == manifest
    outputs, binaries = {}, {"source": digest(source_binary)}
    for name, prepared, single in (("three-role", False, False), ("four-role", True, False), ("one-file", False, True)):
        trial = base / name
        trial.mkdir()
        on = build(candidate, trial, "enabled", True, sanitize, prepared_layout=prepared, single_layout=single)
        off = build(candidate, trial, "disabled", False, sanitize)
        binaries[name] = {"enabled": digest(on), "disabled": digest(off)}
        target = trial / "workspace"
        layout = "four-file" if prepared else "one-file" if single else "three-file"
        install_layout(detached, target, manifest, layout, trial)
        copy_original_action(workspace, target, original_action)
        assert regular_identity(target / original_action, nonempty=True) != source_action_identity
        outputs[name] = matched_foreground(trial, on, off, url, timeout, pending, original, prepared, single,
                                           sources=sources, qualification=qualification)
        assert outputs[name]["original_action_sha256"] == original_action_sha256
        if prepared or single:
            outputs[name]["original_rollback"] = rollback_original(
                trial / "original-rollback", candidate, target, detached, manifest,
                original, pending, url, sanitize, timeout, recall_ids=recall_ids,
                action_receipts=outputs[name]["action_receipts"])
        write_json(trial / "acceptance.json", outputs[name])
        assert audit.verify_snapshot_manifest(sealed) == audit.verify_snapshot_manifest(detached) == manifest
        assert sealed_source_digests(workspace) == original_bytes
    assert outputs["three-role"]["ordered_new_turns"] == outputs["four-role"]["ordered_new_turns"] == outputs["one-file"]["ordered_new_turns"]
    # Event IDs of the common input remain exact; newly allocated event
    # IDs and wall-clock observations in independent processes need not match.
    assert [r[0] for r in outputs["three-role"]["distinct_duplicate_episodes"]] == [
        r[0] for r in outputs["four-role"]["distinct_duplicate_episodes"]] == [
        r[0] for r in outputs["one-file"]["distinct_duplicate_episodes"]]
    reference = outputs["three-role"]
    for name in ("four-role", "one-file"):
        current = outputs[name]
        assert current["common_pending_stages"] == reference["common_pending_stages"], (
            name, "common native revision/digest or delivery stages differ")
        assert current["archive_source_receipts"] == reference["archive_source_receipts"], (
            name, "actual historical source coverage differs")
        assert comparable_model_controls(current["model_receipts"]) == comparable_model_controls(
            reference["model_receipts"]), (name, "model or request controls differ")
    assert comparable_model_controls(outputs["four-role"]["original_rollback"]["model_receipts"]) == comparable_model_controls(
        outputs["one-file"]["original_rollback"]["model_receipts"])
    projection_restarts = {}
    for cut in CUTS:
        projection_restarts[cut] = projection_restart(
            base / ("projection-" + cut), candidate, detached, manifest, original, pending,
            workspace, url, sanitize, timeout, cut, recall_ids=recall_ids)
    capacity = native_capacity_case(base / "native-capacity", candidate, sanitize)
    host_failures = {}
    for layout in ("three-file", "four-file", "one-file"):
        host_failures[layout] = failed_archive_and_interrupted_host(
            base / ("failure-" + layout), candidate, detached, manifest, original,
            workspace, url, sanitize, timeout, layout)
        assert audit.verify_snapshot_manifest(sealed) == audit.verify_snapshot_manifest(detached) == manifest
        assert sealed_source_digests(workspace) == original_bytes
    assert audit.verify_snapshot_manifest(sealed) == audit.verify_snapshot_manifest(detached) == manifest
    assert sealed_source_digests(workspace) == original_bytes
    assert digest(workspace / original_action) == original_action_sha256
    assert regular_identity(workspace / original_action, nonempty=True) == source_action_identity
    verify_detached_action(workspace, qualification)
    return {"manifest": manifest, "restore_receipt": restored, "binaries": binaries,
            "host_failures": host_failures, "native_capacity": capacity,
            "source_native_installation": original[2], "source_native_conversations": original[3],
            "matched": outputs, "projection_restarts": projection_restarts,
            "archive_sources": sources, "qualifying_native_receipt": qualification,
            "source_action_identity": source_action_identity, "action_model_trace": action_model_trace,
            "source_and_seals_unchanged": True}


def execute_archive(base, revision, sanitize, timeout):
    evidence = base / "prepared-host-run.jsonl"
    append_receipt(evidence, {"status": "started", "candidate": revision, "sanitize": sanitize})
    server = thread = None
    try:
        server, thread = fixture.serve()
        result = exercise(base, fixture.REPO, f"http://127.0.0.1:{server.server_port}", sanitize, timeout)
        write_json(base / "prepared-host-result.json", {"candidate": revision, "sanitize": sanitize,
                   "scope": "matched scripted-model original host; one, three and four physical files", **result})
    except BaseException as error:
        append_receipt(evidence, {"status": "failed", "type": type(error).__name__, "message": str(error)})
        raise
    finally:
        if server is not None:
            try:
                server.shutdown()
            finally:
                server.server_close()
        if thread is not None:
            thread.join(timeout=3)
            if thread.is_alive():
                append_receipt(evidence, {"status": "failed", "stage": "model-server-join"})
                raise RuntimeError("fixture model server did not terminate")
    append_receipt(evidence, {"status": "passed", "candidate": revision})


def main():
    if not __debug__:
        raise RuntimeError("prepared host acceptance requires Python assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--progress-timeout", type=int, default=600)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--execute-archive", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.progress_timeout <= 0:
        parser.error("progress timeout must be positive")
    output = None if args.output_dir is None else args.output_dir.absolute()
    if output is not None and (not output.is_dir() or any(output.iterdir()) or
                               any(path.is_symlink() for path in (output, *output.parents))):
        parser.error("output directory must be an existing empty non-symlink directory")
    if args.execute_archive:
        if output is None or fixture.REPO.parent != output.parent:
            parser.error("archive execution requires its own empty sibling fixture directory")
        execute_archive(output, args.candidate, args.sanitize, args.progress_timeout)
        return 0
    with (tempfile.TemporaryDirectory(prefix="r2-prepared-host-") if output is None
          else nullcontext(str(output))) as directory:
        base = Path(directory)
        candidate = base / "candidate"
        revision = archive(args.candidate, candidate)
        run = base / "run"
        run.mkdir()
        env = os.environ.copy()
        if args.sanitize:
            env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
        argv = [sys.executable, "-E", "-s", "-B", str(candidate / DRIVER),
                "--execute-archive", "--candidate", revision, "--output-dir", str(run),
                "--progress-timeout", str(args.progress_timeout)]
        if args.sanitize:
            argv.append("--sanitize")
        subprocess.run(argv, cwd=candidate, env=env, check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
