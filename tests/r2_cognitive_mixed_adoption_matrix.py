#!/usr/bin/env python3
"""G08/G09 matched original installed host adoption and later experience.

The existing 53-root/27-page semantic C seeder supplies one stopped
accepted decision per boundary. Every placement restores the exact same
sealed native/derived cut. The actual core owns subsequent publication,
ACK, formation, reasoning, foreground retrieval and native turn storage.
The loopback model is scripted; this is not real-model accuracy evidence.
"""
from __future__ import annotations

import argparse
from contextlib import closing, contextmanager, redirect_stdout
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import (
    archive, native_snapshot, native_owner_history, store_snapshot, durable_history, preserve_history, ro,
)
from r2_cognitive_native_installation_receipt import append_receipt, native_installation_receipt
from r2_cognitive_native_conversation_receipt import (
    native_conversation_receipt, preserve_conversation_receipt, require_complete_archive,
)
from r2_cognitive_restore_runtime import audit, canonical_paths, sealed_source_digests
from r2_cognitive_restore_layout import digest
from r2_cognitive_installed_native_seed import template_receipt
from r2_cognitive_layout_fixture import LAYOUTS, install_layout, layout_flags, projection_receipt
from r2_cognitive_pending_compatibility import compile_fixture
from r2_cognitive_mixed_extended import (
    PENDING, APPLIED, OBSOLETE, seed, extended_status, mixed_run, semantic_path,
    PRESSURE_QUERY, PRESSURE_PLAN, FEEDBACK_QUERY, CROWDED_FEEDBACK_QUERY, DISPUTED_QUERY,
    verify_malformed_recall_context, verify_fault_conversations, expected_seed_rows,
)
from r2_cognitive_model_observation import ModelObservation, read_model_transcript, canonical_bytes
from r2_cognitive_host_review import verify_review
from r2_cognitive_semantic_backlog import valid_report as valid_semantic_backlog
from r2_cognitive_reasoning_observation import valid_reasoning_observation, has_completed_review_offer
from r2_cognitive_workload_receipts import comparison_evidence, corpus_receipt, foreground_request

DRIVER = Path("tests/r2_cognitive_mixed_adoption_matrix.py")
SCENARIOS = {"adopt": (3, False), "ack-replay": (4, False), "corrected": (3, True),
             "full-review": (6, False), "deferred-review": (6, False),
             "missing": (3, True), "malformed": (3, True)}


def write_json(path, value):
    with path.open("x", encoding="utf-8") as stream:
        json.dump(value, stream, indent=2, allow_nan=False)
        stream.write("\n")


def prepare_common(base, url, boundary, sanitize):
    base.mkdir()
    os.environ["R2_TEST_COGNITIVE"] = "1"
    os.environ["R2_TEST_SANITIZERS"] = str(int(sanitize))
    core = fixture.compile_core(base, accelerate_reflection=False)
    workspace = seed(base, core, url, boundary, installed_native=True, sanitize=sanitize)
    installed = json.loads((base / "installed-seed.json").read_text(encoding="utf-8"))
    native = native_installation_receipt(workspace)
    rows, generation = native_snapshot(workspace)
    history, stores = durable_history(workspace), store_snapshot(workspace)
    assert generation and set(stores) == {"workspace", "queue", "index"}
    assert extended_status(workspace, allow_unstarted=boundary == 6) == (
        0 if boundary == 6 else PENDING, int(boundary == 4), 53 if boundary == 4 else 0)
    main_paths = {**canonical_paths(workspace), **{
        name: workspace / "R2" / name for name in native["owners"]}}
    main_bytes = {name: digest(path) for name, path in main_paths.items()}
    publisher = base / "publish-host-witness"
    compile_fixture(fixture.REPO / "tests/cognitive_mixed_seed_witness_runtime.c",
                    fixture.REPO, publisher, sanitize, log=base / "witness-build.log")
    subprocess.run([publisher, workspace], check=True, timeout=60,
                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    assert {name: digest(path) for name, path in main_paths.items()} == main_bytes
    assert native_installation_receipt(workspace)["initialized"] == native["initialized"]
    assert native_snapshot(workspace) == (rows, generation)
    assert durable_history(workspace) == history and store_snapshot(workspace) == stores
    source_bytes = sealed_source_digests(workspace)
    sealed, detached = base / "sealed", base / "detached"
    audit.create_snapshot_set(workspace / "R2", sealed,
                              gameboy_root=workspace / "Devices/GameBoyAdvance",
                              cognitive_paths=canonical_paths(workspace))
    manifest = audit.verify_snapshot_manifest(sealed)
    assert manifest["status"] == "verified"
    restored = audit.restore_snapshot_set(sealed, detached)
    assert restored["status"] == "restored" and not restored["activated"]
    assert restored["cognitive_handoffs"]["status"] == "checked"
    common = {"workspace": workspace, "sealed": sealed, "detached": detached,
              "manifest": manifest, "source_bytes": source_bytes,
              "rows": rows, "generation": generation, "history": history,
              "stores": stores, "owners": native_owner_history(workspace),
              "native": native_installation_receipt(workspace),
              "conversations": native_conversation_receipt(workspace),
              "installed": installed, "bootstrap_template": base / "native-sealed",
              "boundary": boundary}
    verify_common(common)
    write_json(base / "common.json", {"boundary": boundary, "manifest": manifest,
               "source_sha256": source_bytes, "original_native_events": len(rows),
               "original_generation": generation.hex(), "native_installation": common["native"],
               "bootstrap": installed, "witness_publisher_sha256": digest(publisher),
               "native_conversations": common["conversations"]})
    return common


def verify_common(common):
    assert audit.verify_snapshot_manifest(common["sealed"]) == common["manifest"]
    assert audit.verify_snapshot_manifest(common["detached"]) == common["manifest"]
    assert sealed_source_digests(common["workspace"]) == common["source_bytes"]
    assert template_receipt(common["bootstrap_template"]) == common["installed"]["template"]
    assert native_conversation_receipt(common["workspace"]) == common["conversations"]
    assert native_owner_history(common["workspace"]) == common["owners"]


def install_common(base, common, layout):
    workspace = base / "workspace"
    workspace.rmdir()
    verify_common(common)
    flags = install_layout(common["detached"], workspace, common["manifest"], layout, base)
    assert flags == layout_flags(layout)
    assert native_snapshot(workspace) == (common["rows"], common["generation"])
    assert native_conversation_receipt(workspace) == common["conversations"]
    assert native_owner_history(workspace) == common["owners"]
    current = native_installation_receipt(workspace)
    assert current["initialized"]["sha256"] == common["native"]["initialized"]["sha256"]
    for name, old in common["native"]["owners"].items():
        new = current["owners"][name]
        assert new["identity"] != old["identity"]
        for field in ("required_table", "generation", "schema_sha256", "application_id", "user_version"):
            assert new[field] == old[field], (name, field)
    assert store_snapshot(workspace, **flags) == common["stores"]
    assert durable_history(workspace, **flags) == common["history"]
    boundary = common["boundary"]
    assert extended_status(workspace, layout, allow_unstarted=boundary == 6) == (
        0 if boundary == 6 else PENDING, int(boundary == 4), 53 if boundary == 4 else 0)
    if flags["prepared_layout"]:
        assert projection_receipt(workspace, require_current=True)["head"] == 0
    installed = {**common["installed"], "native_installation_after": current}
    verify_common(common)
    return {"installed": installed, "bootstrap_template": common["bootstrap_template"]}


@contextmanager
def model_controls(args):
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
        fixture.LocalOllama.compatibility_retrieval_plans = (
            {PRESSURE_QUERY: PRESSURE_PLAN, FEEDBACK_QUERY: "reported\npreference",
             CROWDED_FEEDBACK_QUERY: PRESSURE_PLAN, DISPUTED_QUERY: "reported\npreference"}
            if args.feedback_revision else {})
        fixture.LocalOllama.reflection_no_action = args.feedback_revision
    try:
        yield
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.compatibility_retrieval_plans = {}
            fixture.LocalOllama.compatibility_reasoning = None
            fixture.LocalOllama.reflection_no_action = False


def run_trial(base, common, layout, url, args, sanitize):
    base.mkdir()
    os.environ["R2_TEST_COGNITIVE"] = "1"
    os.environ["R2_TEST_SANITIZERS"] = str(int(sanitize))
    core = fixture.compile_core(base, accelerate_reflection=False,
                                accelerate_cognitive_model=args.feedback_revision,
                                **layout_flags(layout))
    binary_sha256 = digest(core)
    installed = install_common(base, common, layout)
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    failure = None
    with model_controls(args):
        with fixture.LocalOllama.lock:
            if fixture.LocalOllama.request_observer is not None:
                raise RuntimeError("model observer already attached")
            fixture.LocalOllama.request_observer = observer
        try:
            result = mixed_run(base, core, url, args, layout=layout, common=installed, observer=observer)
        except BaseException as error:
            failure = error
            raise
        finally:
            with fixture.LocalOllama.lock:
                fixture.LocalOllama.request_observer = None
            try:
                receipt = observer.retain(base / "model-transcript.json")
                verify_common(common)
            except Exception as error:
                if failure is None:
                    raise
                failure.add_note("Model/common evidence retention failed: " + str(error))
    if digest(core) != binary_sha256:
        raise ValueError("executed semantic host binary identity changed")
    result.update(binary_sha256=binary_sha256, model_observation=receipt,
                  common_manifest_sha256=common["manifest"]["manifest_sha256"],
                  trial=base.name, enabled=True, drain_observer="poll")
    verify_retained_native(base, result, args.boundary, args.source_fault)
    verify_trial_transcript(base, result, full_review=args.boundary == 6, defer_review=args.defer_review,
                            malformed=args.source_fault == "malformed")
    write_json(base / "result.json", result)
    return result


def verify_retained_native(base, trial, boundary, source_fault):
    """Bind reported cohorts and immutable archive receipts to stopped owners."""
    workspace = base / "workspace"
    common_base = base.parent.parent / f"common-{boundary}"
    common = json.loads((common_base / "common.json").read_text(encoding="utf-8"))
    common_workspace = common_base / "workspace"
    original = native_conversation_receipt(common_workspace)
    original_rows, original_generation = native_snapshot(common_workspace)
    require_complete_archive(original, original_rows, "mixed-adoption/retained-common")
    if (original_generation is None or original_generation.hex() != common["original_generation"] or
            len(original_rows) != common["original_native_events"] or
            original != common["native_conversations"]) or (
            sealed_source_digests(common_workspace) != common["source_sha256"] or
            audit.verify_snapshot_manifest(common_base / "sealed") != common["manifest"] or
            audit.verify_snapshot_manifest(common_base / "detached") != common["manifest"] or
            common["manifest"]["manifest_sha256"] != trial["common_manifest_sha256"]):
        raise ValueError("retained common native evidence differs")
    post_fault = trial["post_fault_native_conversations"]
    initial = trial["initial_native_conversations"]
    stopped = trial["stopped_native_conversations"]
    final = native_conversation_receipt(workspace)
    if type(stopped) is not list or len(stopped) != 2 or (
            final != trial["native_conversations"] or final != stopped[-1]):
        raise ValueError("retained stopped native archive evidence differs")
    root = common["bootstrap"]["native_base"] + 1
    verify_fault_conversations(original, post_fault, root, source_fault)
    wanted = expected_seed_rows(original_rows, root, source_fault)
    rows, generation = native_snapshot(workspace)
    if (generation != original_generation or
            any(rows.get(event) != row for event, row in wanted.items()) or
            set(trial["initial_native_cohorts"]["seed"]) != set(wanted) or
            (source_fault == "missing" and root in rows)):
        raise ValueError("retained selected native source mutation or generation differs")
    require_complete_archive(post_fault, wanted, "mixed-adoption/retained-post-fault")
    previous = post_fault
    for label, current in (("initial", initial), ("before-restart", stopped[0]), ("final", final)):
        ids = {record["event_id"] for record in current["records"]}
        if not ids <= set(rows):
            raise ValueError(f"retained {label} native row inventory differs")
        require_complete_archive(current, ids, f"mixed-adoption/retained-{label}")
        preserve_conversation_receipt(previous, current, f"mixed-adoption/retained-{label}")
        previous = current
    preserve_history(native_owner_history(common_workspace), native_owner_history(workspace),
                     "mixed-adoption/retained-final-owners")
    initial_ids = {row["event_id"] for row in initial["records"]}
    final_ids = {row["event_id"] for row in final["records"]}
    for label, ids, cohorts, expected in (
            ("initial", initial_ids, trial["initial_native_cohorts"], trial["initial_corpus"]),
            ("final", final_ids, trial["native_cohorts"], trial["corpus"])):
        selected_rows = {event: rows[event] for event in ids}
        actual = corpus_receipt(selected_rows, cohorts, generation)
        if actual != expected or actual["unassigned"]["count"]:
            raise ValueError(f"retained {label} native cohort evidence differs")
    require_complete_archive(final, rows, "mixed-adoption/retained-final")
    # The original child computes its cut from the stopped roles. Its
    # retained result must not substitute two agreeing digest strings for
    # the actual source/target row and receipt proof on parent readback.
    expected_cut = (projection_receipt(workspace, require_current=True)
                    if trial["physical_layout"] == "four-file" else None)
    if trial["closed_projection"] != expected_cut:
        raise ValueError("retained semantic projection cut differs")


def verify_foreground_transport(records, controls, rows, foreground_ids, before_restart_ids):
    """Rebuild the scripted foreground controls and exact archived exchanges."""
    observed = []
    exchanges = []
    phases = []
    for record in records:
        if record["stage"] != "foreground_answer":
            continue
        if record["phase"] not in ("initial_process", "restart_process") or record["response"] is None:
            raise ValueError("unexpected or incomplete mixed-adoption foreground exchange")
        payload = record["request"]
        marker = payload["messages"][-1]["content"]
        observed.append(foreground_request(payload, marker))
        response = record["response"]["message"]["content"]
        exchanges.append(("conversation", "conversation_turn", "r2_talk", marker, response))
        phases.append(record["phase"])
    if not observed or observed != controls or len({item["marker"] for item in observed}) != len(observed):
        raise ValueError("retained mixed-adoption foreground request inventory differs")
    ids = list(foreground_ids)
    if (len(ids) != len(set(ids)) or not set(ids) <= set(rows) or
            [rows[event] for event in sorted(ids)] != exchanges):
        raise ValueError("retained mixed-adoption foreground native exchanges differ")
    prior = set(before_restart_ids)
    expected_phases = ["initial_process" if event in prior else "restart_process" for event in sorted(ids)]
    if phases != expected_phases:
        raise ValueError("retained mixed-adoption foreground restart boundary differs")


def verify_trial_transcript(base, trial, *, full_review=False, defer_review=False, malformed=False):
    records, receipt = read_model_transcript(base, trial["model_observation"], fixture.CONVERSATION_OPENING)
    workspace = base / "workspace"
    rows, generation = native_snapshot(workspace)
    before_restart_ids = {record["event_id"] for record in trial["stopped_native_conversations"][0]["records"]}
    verify_foreground_transport(records, trial["foreground_requests"], rows,
                                trial["native_cohorts"]["foreground"], before_restart_ids)
    if not valid_reasoning_observation(receipt, strict=True):
        raise ValueError("retained reasoning offers do not satisfy semantic scope")
    if malformed:
        verify_malformed_recall_context(record["request"] for record in records)
    review = trial.get("full_host_review")
    if full_review:
        if not review or not review.get("roots") or review["candidate"] <= 0:
            raise ValueError("complete native review timing identity missing")
        # The common seed fixes the thread, candidate and first root.
        # Rebuild the receipt from the stopped workspace and actual offers.
        common_base = base.parent.parent / f"common-{SCENARIOS['full-review'][0]}"
        common = json.loads((common_base / "common.json").read_text(encoding="utf-8"))
        common_workspace = common_base / "workspace"
        seed_base = common["bootstrap"]["native_base"]
        with closing(ro(semantic_path(common_workspace, "workspace"))) as db:
            ((thread,),) = db.execute("SELECT id FROM ci_thread").fetchall()
        with closing(ro(semantic_path(common_workspace, "knowledge"))) as db:
            ((candidate,),) = db.execute(
                "SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL"
            ).fetchall()
        with closing(ro(semantic_path(workspace, "workspace", trial["physical_layout"]))) as db:
            db.execute("BEGIN")
            retained = verify_review(db, records, thread, candidate, seed_base, generation,
                                     defer=defer_review)
        # The historical restart cut was checked at stop and reopen.
        reported = {key: value for key, value in review.items() if key != "restart_cut"}
        if canonical_bytes(retained) != canonical_bytes(reported):
            raise ValueError("retained semantic review receipts or observed offers differ")
    elif review is not None:
        raise ValueError("unexpected full review timing")


def compare_trials(results, corrected, *, full_review=False, defer_review=False, source_fault=None):
    if defer_review and not full_review:
        raise ValueError("deferred review requires full review")
    if full_review and corrected:
        raise ValueError("full review and pre-publication correction are distinct scenarios")
    if source_fault not in (None, "corrected", "missing", "malformed") or (source_fault and not corrected):
        raise ValueError("invalid requested source fault")
    if [r["physical_layout"] for r in results] != list(LAYOUTS):
        raise ValueError("complete ordered semantic layout inventory required")
    compared = comparison_evidence(results)
    if not compared["matched_corpus_and_foreground_controls"]:
        raise ValueError("matched semantic corpus/model controls differ: " + str(compared["mismatches"]))
    baseline = results[0]
    for trial in results:
        if not valid_reasoning_observation(trial.get("model_observation"), strict=True):
            raise ValueError("actual semantic reasoning offer evidence incomplete")
        if not valid_semantic_backlog(trial.get("semantic_backlog"), trial["physical_layout"], True):
            raise ValueError("stopped semantic backlog evidence incomplete")
        if trial["common_manifest_sha256"] != baseline["common_manifest_sha256"] or trial["initial_corpus"] != baseline["initial_corpus"]:
            raise ValueError("common source corpus/identity differs")
        if (trial["post_fault_native_conversations"] != baseline["post_fault_native_conversations"] or
                trial["initial_native_conversations"] != baseline["initial_native_conversations"]):
            raise ValueError("matched initial native archive allocations differ")
        if corrected:
            if tuple(trial["terminal"][:2]) != (OBSOLETE, 0) or trial["feedback_revision_receipt"] is not None:
                raise ValueError("changed native basis incorrectly authorized adoption")
            if source_fault is not None:
                observed, reference = trial.get("source_fault"), baseline.get("source_fault")
                if not observed or not reference or observed["kind"] != source_fault or observed["before"] != reference["before"]:
                    raise ValueError("matched source fault identity differs")
                fields = ("event", "generation", "revision", "status", "known", "digest")
                if any(observed["after"][field] != reference["after"][field] for field in fields):
                    raise ValueError("matched source fault revision outcome differs")
                if source_fault == "missing" and observed.get("current_receipt_absent") is not True:
                    raise ValueError("missing source still has a current receipt")
                if source_fault == "malformed" and observed.get("malformed_context_excluded") is not True:
                    raise ValueError("malformed source context exclusion unverified")
        else:
            if tuple(trial["terminal"]) != (APPLIED, 1, 53):
                raise ValueError("original adoption did not complete")
            recall, feedback, disputed = (trial[k] for k in ("foreground_recall_receipt", "feedback_revision_receipt", "disputed_followup"))
            if not recall or not feedback or not disputed or (
                    (recall["candidate"], recall["result"]) != (disputed["candidate"], disputed["result"]) or
                    feedback["event"] != recall["event"] or disputed["event"] == recall["event"]):
                raise ValueError("actual foreground feedback/dispute chain incomplete")
            if (recall["candidate"], recall["result"]) != (
                    baseline["foreground_recall_receipt"]["candidate"], baseline["foreground_recall_receipt"]["result"]):
                raise ValueError("common adopted candidate/result identity differs")
        if full_review:
            review = trial.get("full_host_review")
            reference = baseline.get("full_host_review")
            if (not review or not reference or review["assessments"] != 53 or
                    review["synthesis_pages"] != 27 or len(review["roots"]) != 53 or
                    len(review["synthesis_ranges"]) != 27 or review["roots"] != reference["roots"] or
                    review["synthesis_ranges"] != reference["synthesis_ranges"] or
                    review["candidate"] != recall["candidate"]):
                raise ValueError("complete actual-host review evidence differs")
            if not has_completed_review_offer(trial["model_observation"],review["candidate"],53,
                                               deferred=defer_review):
                raise ValueError("completed semantic review was not observed in actual model offer")
            if defer_review:
                retry = review.get("retry")
                prior = reference.get("retry")
                if (not retry or not prior or retry["first_pass_assessments"] != 52 or
                        retry["first_pass_deferrals"] != 1 or retry["prior_dispositions_revisited"] != 53 or
                        (retry["deferred_event"], retry["deferred_revision"]) !=
                        (prior["deferred_event"], prior["deferred_revision"]) or
                        [retry["deferred_event"], retry["deferred_revision"]] != review["roots"][16]):
                    raise ValueError("matched deferred review evidence differs")
                cut = review.get("restart_cut")
                if (not cut or cut["before_stop"] != cut["reopened"] or
                        cut["before_stop"]["event"] != retry["deferred_event"] or
                        cut["before_stop"]["revision"] != retry["deferred_revision"] or
                        cut["before_stop"]["receipt"] != retry["deferral_receipt"] or
                        len(cut["before_stop"]["assessed_prefix"]) != 16 or
                        cut["next_native_event"] != retry["deferred_event"] + 1 or
                        [cut["next_native_event"],cut["next_revision"]] != review["roots"][17]):
                    raise ValueError("durable deferred restart boundary missing")
                timing = retry["timing"]
                import math
                elapsed = cut["deferral_offer_to_restart_offer_ms"]
                if type(elapsed) not in (float, int) or not math.isfinite(elapsed) or elapsed < 0:
                    raise ValueError("invalid deferred restart offer interval")
                names = ("deferred_revisit_lower_ms", "deferred_revisit_upper_ms",
                         "first_to_adoption_offer_ms", "retry_offer_to_revisit_ms")
                if (any(type(timing[k]) not in (float, int) or not math.isfinite(timing[k]) or timing[k] < 0
                        for k in names) or not
                        timing[names[3]] <= timing[names[0]] <= timing[names[1]] <= timing[names[2]]):
                    raise ValueError("deferred review timing bounds differ")
            elif review.get("retry") is not None:
                raise ValueError("ordinary review contains unexpected retry evidence")
        if trial["progress"]["cohorts"]["foreground"]["remaining"]:
            raise ValueError("final actual foreground archive not acknowledged")
        if trial["physical_layout"] == "four-file":
            cut = trial["closed_projection"]
            if not cut or not cut["acknowledged"] == cut["applied"] == cut["head"] or cut["ack_digest"] != cut["applied_digest"]:
                raise ValueError("four-file semantic projection not current")
    return compared


def execute(base, revision, args):
    evidence = base / "matrix.jsonl"
    scenarios = args.scenario or list(SCENARIOS)
    append_receipt(evidence, {"status": "started", "revision": revision,
                   "sanitize": args.sanitize, "scenarios": scenarios, "layouts": LAYOUTS})
    server = thread = None
    stage = "model-server-start"
    try:
        server, thread = fixture.serve()
        stage = "matrix"
        url = f"http://127.0.0.1:{server.server_port}"
        common = {}
        outputs = {}
        failures = []
        for name in scenarios:
            boundary, corrected = SCENARIOS[name]
            if boundary not in common:
                common[boundary] = prepare_common(base / f"common-{boundary}", url, boundary, args.sanitize)
            current = common[boundary]
            scenario = base / name
            scenario.mkdir()
            run_args = SimpleNamespace(boundary=boundary, installed_native=True,
                        correct_before_publication=corrected, feedback_revision=not corrected,
                        source_fault=name if corrected else None,
                        defer_review=name == "deferred-review",
                        crowd_recall=not corrected, history=args.history, turns=args.turns,
                        interval=args.interval, wait_seconds=args.wait_seconds)
            results = []
            for layout in LAYOUTS:
                append_receipt(evidence, {"status": "started", "scenario": name, "layout": layout})
                try:
                    result = run_trial(scenario / layout, current, layout, url, run_args, args.sanitize)
                except Exception as error:
                    append_receipt(evidence, {"status": "failed", "scenario": name, "layout": layout,
                                   "type": type(error).__name__, "message": str(error)})
                    verify_common(current)
                    failures.append(f"{name}/{layout}: {type(error).__name__}: {error}")
                    continue
                results.append(result)
                append_receipt(evidence, {"status": "passed", "scenario": name, "layout": layout})
            if len(results) != len(LAYOUTS):
                continue
            try:
                compared = compare_trials(results, corrected, full_review=boundary == 6,
                                          defer_review=name == "deferred-review",
                                          source_fault=name if corrected else None)
            except ValueError as error:
                append_receipt(evidence, {"status": "failed", "scenario": name, "stage": "comparison",
                               "type": type(error).__name__, "message": str(error)})
                verify_common(current)
                failures.append(f"{name}/comparison: {error}")
                continue
            if boundary == 6:
                compared["review_pass_timing_by_layout"] = {r["physical_layout"]: r["full_host_review"]["pass_timing"]
                                                            for r in results}
            outputs[name] = {"comparison": compared, "trials": results}
            write_json(scenario / "comparison.json", compared)
            verify_common(current)
        if failures:
            raise ValueError("incomplete semantic matrix: " + "; ".join(failures))
        write_json(base / "matrix-result.json", {"revision": revision, "sanitize": args.sanitize,
                   "scenarios": outputs, "scope": "actual original host, scripted semantic model, common installed source"})
    except BaseException as error:
        append_receipt(evidence, {"status": "failed", "stage": stage,
                                  "type": type(error).__name__, "message": str(error)})
        raise
    finally:
        active_error = sys.exc_info()[1]
        if server is not None:
            try:
                try:
                    server.shutdown()
                finally:
                    server.server_close()
                thread.join(timeout=3)
                if thread.is_alive():
                    raise RuntimeError("fixture model server did not terminate")
            except Exception as error:
                append_receipt(evidence, {"status": "failed", "stage": "model-server-cleanup",
                                          "type": type(error).__name__, "message": str(error)})
                if active_error is None:
                    raise
                active_error.add_note("Model fixture cleanup failed: " + str(error))
    append_receipt(evidence, {"status": "passed", "revision": revision, "scenarios": scenarios})


def verify_semantic_matrix_transcripts(base, report, revision, scenarios, sanitize):
    """Independently verify the requested archived child's transcript inventory."""
    if (report["revision"] != revision or report["sanitize"] is not sanitize or
            type(report["scenarios"]) is not dict or set(report["scenarios"]) != set(scenarios)):
        raise ValueError("retained semantic matrix identity differs")
    for name in scenarios:
        boundary, corrected = SCENARIOS[name]
        defer_review = name == "deferred-review"
        trials = report["scenarios"][name]["trials"]
        if type(trials) is not list or [t["physical_layout"] for t in trials] != list(LAYOUTS):
            raise ValueError("retained semantic matrix layout inventory differs")
        for trial in trials:
            layout = trial["physical_layout"]
            if trial["trial"] != layout or trial["enabled"] is not True:
                raise ValueError("retained semantic trial identity differs")
            trial_root = base / name / layout
            binary = trial_root / "r2-offline-conversation"
            if binary.is_symlink() or not binary.is_file() or digest(binary) != trial["binary_sha256"]:
                raise ValueError("retained semantic host binary identity differs")
            verify_retained_native(trial_root, trial, boundary, name if corrected else None)
            verify_trial_transcript(trial_root, trial, full_review=boundary == 6,
                                    defer_review=defer_review, malformed=name == "malformed")
        compared = compare_trials(trials, corrected, full_review=boundary == 6,
                                  defer_review=defer_review, source_fault=name if corrected else None)
        if boundary == 6:
            compared["review_pass_timing_by_layout"] = {
                t["physical_layout"]: t["full_host_review"]["pass_timing"] for t in trials}
        if canonical_bytes(compared) != canonical_bytes(report["scenarios"][name]["comparison"]):
            raise ValueError("retained semantic comparison differs")


def main():
    if not __debug__:
        raise RuntimeError("semantic matrix requires Python assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--scenario", action="append", choices=SCENARIOS)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--history", type=int, default=4096)
    parser.add_argument("--turns", type=int, default=32)
    parser.add_argument("--interval", type=float, default=.5)
    parser.add_argument("--wait-seconds", type=int, default=900)
    parser.add_argument("--execute-archive", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    output = args.output_dir.absolute()
    if (not output.is_dir() or any(output.iterdir()) or
            any(path.is_symlink() for path in (output, *output.parents))):
        parser.error("output must be an existing empty private regular directory")
    if min(args.history, args.turns, args.wait_seconds) <= 0 or args.interval < 0:
        parser.error("positive sizes/timeout and nonnegative interval required")
    if args.scenario and len(args.scenario) != len(set(args.scenario)):
        parser.error("duplicate scenario")
    if args.execute_archive:
        if fixture.REPO.parent != output.parent:
            parser.error("archive execution requires a sibling run directory")
        execute(output, args.candidate, args)
        return 0
    candidate = output / "candidate"
    revision = archive(args.candidate, candidate)
    run = output / "run"
    run.mkdir()
    env = os.environ.copy()
    if args.sanitize:
        env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
    argv = [sys.executable, "-E", "-s", "-B", str(candidate / DRIVER),
            "--execute-archive", "--candidate", revision, "--output-dir", str(run),
            "--history", str(args.history), "--turns", str(args.turns),
            "--interval", str(args.interval), "--wait-seconds", str(args.wait_seconds)]
    for name in args.scenario or ():
        argv += ["--scenario", name]
    if args.sanitize:
        argv.append("--sanitize")
    subprocess.run(argv, cwd=candidate, env=env, check=True)
    report = json.loads((run / "matrix-result.json").read_text(encoding="utf-8"))
    verify_semantic_matrix_transcripts(run, report, revision, args.scenario or list(SCENARIOS), args.sanitize)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
