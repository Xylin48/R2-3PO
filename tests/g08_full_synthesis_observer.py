"""Observe all 27 durable synthesis pages and bounded subsequent owner progress."""
import argparse
from contextlib import closing
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import tarfile
import time
from types import SimpleNamespace
import zipfile

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import await_condition, native_snapshot
from r2_cognitive_host_review import deferred_restart_choice, verified_choices
from r2_cognitive_layout_fixture import activate_environment, projection_receipt
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_extended import semantic_path
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation
from g08_boundary_observation import observe


def digest(data):
    return hashlib.sha256(data).hexdigest()


def assessment_state(workspace):
    path = semantic_path(workspace, "workspace", "four-file")
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True, timeout=.5)) as db:
        db.execute("BEGIN")
        counts = db.execute(
            "SELECT count(*) FROM ci_extended_assessment GROUP BY start_version ORDER BY start_version"
        ).fetchall()
        deferrals, = db.execute("SELECT count(*) FROM ci_extended_deferred_v1").fetchone()
        pages = db.execute(
            "SELECT receipt,version,from_count,through_count FROM ci_extended_synthesis "
            "WHERE thread=1 AND start_version=56 ORDER BY through_count").fetchall()
    return [row[0] for row in counts], deferrals, pages


def assessment_records(records, candidate, base):
    return [(record, stage) for record, _, stage, answer in verified_choices(
        records, candidate, base, defer=True
    ) if "extended_review" in answer and stage["review_pass"] == 2]


PAGE_COUNT = 27
PROCESS_BOUND_S = 600
POST_SYNTHESIS_BOUND_S = 180


def synthesis_records(records, candidate, base):
    return [(record, request, stage) for record, request, stage, answer in verified_choices(
        records, candidate, base, defer=True
    ) if "extended_synthesis" in answer and stage["review_pass"] == 2]


def validate_prefix(pages):
    assert len(pages) <= PAGE_COUNT
    assert [row[2:] for row in pages] == [
        (first, min(first + 2, 53)) for first in range(0, 2 * len(pages), 2)
    ], pages


def retain_stop_state(trial, counts, deferrals, pages, visibility, child_status, fail_report):
    partial = {"counts": counts, "deferrals": deferrals, "pages": pages,
               "visibility": visibility, "native_exit_status": child_status}
    (trial / "stop-state.json").write_text(json.dumps(partial, indent=2) + "\n")
    if fail_report:
        raise RuntimeError("injected postprocessor failure after durable capture")


def main():
    cli = argparse.ArgumentParser()
    cli.add_argument("archive", type=Path)
    cli.add_argument("trial", type=Path)
    cli.add_argument("--binary", type=Path)
    cli.add_argument("--binary-sha256")
    cli.add_argument("--fail-report", action="store_true")
    args = cli.parse_args()
    args.trial = args.trial.resolve()
    assert bool(args.binary) == bool(args.binary_sha256)
    assert fixture.REPO.resolve() == Path(os.environ['G08_EXPECT_SOURCE_ROOT']).resolve()
    args.trial.mkdir()
    if args.binary is None:
        binary = fixture.compile_core(args.trial, accelerate_reflection=False, prepared_layout=True,
                                      accelerate_cognitive_model=True)
    else:
        binary = args.trial / "r2-offline-conversation"
        shutil.copy2(args.binary, binary)
        assert digest(binary.read_bytes()) == args.binary_sha256
    raw = args.archive.read_bytes()
    assert digest(raw) == "3833a968673282eba3589cc588b3c5218c6e454684583ad9e331aa46533b133a"
    prefix = "matched/run/deferred-review/four-file/workspace"
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        assert archive.testzip() is None and archive.namelist() == ["matched.tar.xz"]
        inner = archive.read("matched.tar.xz")
    assert digest(inner) == "aff79ac893c83559d35c6ca3efddd457f2900194991f9f2122d087e44d58cd6c"
    origin = args.trial / "input"
    with tarfile.open(fileobj=io.BytesIO(inner)) as archive:
        assert archive.extractfile("revision").read().strip() == b"46eae71a4760a7daeb4e247af809fb5140ec6532"
        assert archive.extractfile("exit-status").read().strip() == b"1"
        base = json.load(archive.extractfile("matched/run/common-6/common.json"))["bootstrap"]["native_base"]
        entries = [row for row in archive.getmembers() if row.name.startswith(prefix + "/")]
        assert entries
        archive.extractall(origin, members=entries, filter="data")
    workspace = args.trial / "workspace"
    shutil.copytree(origin / prefix, workspace, dirs_exist_ok=True)
    shutil.rmtree(origin)
    # SQLite can recover a hot journal only in this detached copy.
    for journal in workspace.rglob("*.db-journal"):
        with closing(sqlite3.connect(journal.with_name(journal.name[:-8]))) as db:
            assert db.execute("PRAGMA quick_check").fetchall() == [("ok",)]
    initial_native = native_snapshot(workspace)
    assert len(initial_native[0]) == 4230 and assessment_state(workspace) == ([52, 46], 1, [])
    cut = projection_receipt(workspace, require_current=True, verify_current_rows=True)
    assert cut["head"] == cut["applied"] == cut["acknowledged"] == 9646
    index = semantic_path(workspace, "knowledge", "four-file")
    with closing(sqlite3.connect(index.as_uri() + "?mode=ro", uri=True)) as db:
        ((candidate,),) = db.execute(
            "SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL"
        ).fetchall()

    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    last_sample_start_ns = None
    visibility = []
    child_status = None
    stop_error = None
    poll_error = None
    boundary_samples = []
    last_boundary = None
    page_complete_at = None
    endpoint = "process-bound-or-exit"
    server, thread = fixture.serve()
    log = args.trial / "continued.log"
    try:
        env = fixture.runtime_environment(workspace, f"http://127.0.0.1:{server.server_port}", 8192)
        activate_environment(env, "four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)):
            with fixture.LocalOllama.lock:
                fixture.LocalOllama.request_observer = observer
                fixture.LocalOllama.compatibility_reasoning = lambda payload: deferred_restart_choice(
                    payload, candidate, base, before_restart=False
                )
            with log.open("w") as output:
                child = subprocess.Popen([str(binary)], cwd=workspace, env=env, stdin=subprocess.PIPE,
                                         stdout=output, stderr=subprocess.STDOUT, text=True)
                start = time.monotonic()
                try:
                    await_condition(child, log, lambda: "R2-3PO ONLINE" in log.read_text(errors="replace"))
                    while child.poll() is None and time.monotonic() - start < PROCESS_BOUND_S:
                        sample_start_ns = time.monotonic_ns() - observer.started_ns
                        try:
                            counts, _, pages = assessment_state(workspace)
                        except sqlite3.OperationalError as error:
                            if "locked" not in str(error).lower():
                                raise
                        else:
                            seen_ns = time.monotonic_ns() - observer.started_ns
                            validate_prefix(pages)
                            if pages:
                                assert counts == [52, 53]
                            for page in pages[len(visibility):]:
                                sample = {
                                    "page": page,
                                    "visible_ns": seen_ns,
                                    "previous_sample_start_ns": last_sample_start_ns,
                                }
                                visibility.append(sample)
                                with (args.trial / "visibility.jsonl").open("a") as witness:
                                    witness.write(json.dumps(sample) + "\n")
                            last_sample_start_ns = sample_start_ns
                            if len(pages) == PAGE_COUNT:
                                if page_complete_at is None:
                                    page_complete_at = time.monotonic()
                                try:
                                    boundary = observe(workspace)
                                except sqlite3.OperationalError as error:
                                    if "locked" not in str(error).lower():
                                        raise
                                else:
                                    key = {k:v for k,v in boundary.items() if not k.endswith("_sample_ns")}
                                    if key != last_boundary:
                                        boundary_samples.append(boundary)
                                        with (args.trial / "boundary.jsonl").open("a") as witness:
                                            witness.write(json.dumps(boundary) + "\n")
                                        last_boundary = key
                                    if boundary["applied_with_matching_publication_and_proof"]:
                                        endpoint = "observed-applied-and-publication"
                                        break
                                if time.monotonic() - page_complete_at >= POST_SYNTHESIS_BOUND_S:
                                    endpoint = "post-synthesis-bound"
                                    break
                        time.sleep(.25)
                    if endpoint == "process-bound-or-exit":
                        endpoint = "native-exit-before-stop" if child.poll() is not None else "process-bound"
                except Exception as error:
                    poll_error = error
                finally:
                    if child.poll() is None:
                        try:
                            stop_trial(child)
                        except (AssertionError, BrokenPipeError, subprocess.TimeoutExpired) as error:
                            stop_error = error
                            if child.poll() is None:
                                child.kill()
                                child.wait()
                    if child.stdin is not None:
                        child.stdin.close()
                    child_status = child.returncode
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.request_observer = None
            fixture.LocalOllama.compatibility_reasoning = None
        observer.retain(args.trial / "model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
        assert not thread.is_alive()

    counts, deferrals, pages = assessment_state(workspace)
    # Save the committed prefix before any later boundary formatting or assertion.
    retain_stop_state(args.trial, counts, deferrals, pages, visibility, child_status, False)
    final_boundary = None
    final_error = None
    try:
        final_boundary = observe(workspace)
    except Exception as error:
        final_error = error
    (args.trial / "boundary-stopped.json").write_text(json.dumps({
        "observer_started_ns": observer.started_ns, "process_bound_s": PROCESS_BOUND_S,
        "post_synthesis_bound_s": POST_SYNTHESIS_BOUND_S, "endpoint": endpoint,
        "live_samples": boundary_samples, "stopped_observation": final_boundary,
        "poll_error": repr(poll_error) if poll_error is not None else None,
        "final_observation_error": repr(final_error) if final_error is not None else None,
    }, indent=2) + "\n")
    if args.fail_report:
        raise RuntimeError("injected postprocessor failure after durable capture")
    if final_error is not None:
        raise RuntimeError("stopped boundary read failed after durable capture") from final_error
    if poll_error is not None:
        raise RuntimeError("observer polling failed after durable capture") from poll_error
    if stop_error is not None:
        raise RuntimeError("original native shutdown failed after durable capture") from stop_error
    assert child_status == 0
    assert native_snapshot(workspace) == initial_native
    assert counts == [52, 53] and deferrals == 1
    assert len(pages) == len(visibility) == PAGE_COUNT
    validate_prefix(pages)
    chosen = assessment_records(observer.records, candidate, base)
    assert len(chosen) == 7
    records = [record for record, _ in chosen]
    events = [stage["next_native_event"] for _, stage in chosen]
    clocks = [record["request_elapsed_ns"] for record in records]
    assert events == list(range(base + 47, base + 54)) and clocks == sorted(set(clocks))
    for path in workspace.rglob("*.db"):
        with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
            assert db.execute("PRAGMA quick_check").fetchall() == [("ok",)]
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
    # Read back actual disposition rows, not only the five model requests.
    path = semantic_path(workspace, "workspace", "four-file")
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        db.execute("BEGIN")
        rows = db.execute("SELECT * FROM ci_extended_assessment ORDER BY thread,start_version,ordinal").fetchall()
        def canonical(row):
            return [v.hex() if isinstance(v,bytes) else v for v in row]
        table_hash = digest(json.dumps([canonical(row) for row in rows],separators=(",",":")).encode())
        semantic = [canonical(row) for row in db.execute(
            "SELECT thread,start_version,ordinal,generation,native_id,revision,digest,kind,note "
            "FROM ci_extended_assessment ORDER BY thread,start_version,ordinal")]
        semantic_hash = digest(json.dumps(semantic,separators=(",",":")).encode())
    offers = synthesis_records(observer.records, candidate, base)
    assert len(offers) >= len(pages)
    offers = offers[:len(pages)]
    for (record, _, stage), page, sample in zip(offers, pages, visibility, strict=True):
        assert tuple(sample["page"]) == page
        assert stage["integrated_rationales"] == page[2]
        assert clocks[-1] <= record["request_elapsed_ns"] <= sample["visible_ns"]
    synth_offer_ns = offers[0][0]["request_elapsed_ns"]
    first_visible_ns = visibility[0]["visible_ns"]
    final_projection = projection_receipt(workspace, require_current=False, verify_current_rows=True)
    result = {"native_base": base, "candidate": candidate,
              "first_synthesis_offer_ns": synth_offer_ns, "first_synthesis_visible_ns": first_visible_ns,
              "synthesis_pages_at_stop": len(pages),
              "visibility": visibility,
              "synthesis_offer_ns": [record["request_elapsed_ns"] for record, _, _ in offers],
              "final_projection": final_projection, "observer_started_ns": observer.started_ns, "events": events, "request_elapsed_ns": clocks, "offer_span_ns": clocks[-1] - clocks[0],
              "assessment_rows_sha256":table_hash,"assessment_semantic_sha256":semantic_hash,"initial_counts":[52,46],"final_counts":[52,53],
              "native_rows": len(initial_native[0]), "initial_projection": cut,
              "endpoint": endpoint, "boundary_samples": len(boundary_samples),
              "binary_sha256": digest(binary.read_bytes())}
    print(json.dumps(result, sort_keys=True), flush=True)
    (args.trial / "result.json").write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()
