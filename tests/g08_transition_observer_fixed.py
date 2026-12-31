"""Observe the first durable synthesis on the original deferred restart path."""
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


def main():
    cli = argparse.ArgumentParser()
    cli.add_argument("archive", type=Path)
    cli.add_argument("trial", type=Path)
    args = cli.parse_args()
    assert fixture.REPO.resolve() == Path(os.environ['G08_EXPECT_SOURCE_ROOT']).resolve()
    args.trial.mkdir()
    binary = fixture.compile_core(args.trial, accelerate_reflection=False, prepared_layout=True,
                                  accelerate_cognitive_model=True)
    raw = args.archive.read_bytes()
    assert digest(raw) == "3833a968673282eba3589cc588b3c5218c6e454684583ad9e331aa46533b133a"
    prefix = "matched/run/deferred-review/four-file/workspace"
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        assert archive.testzip() is None and archive.namelist() == ["matched.tar.xz"]
        inner = archive.read("matched.tar.xz")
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
    last_without_page_ns = None
    first_visible_ns = None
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
                    while child.poll() is None and time.monotonic() - start < 180:
                        try:
                            counts, _, pages = assessment_state(workspace)
                        except sqlite3.OperationalError as error:
                            if "locked" not in str(error).lower():
                                raise
                        else:
                            seen_ns = time.monotonic_ns() - observer.started_ns
                            if pages:
                                assert counts == [52, 53] and pages[0][2:] == (0, 2)
                                first_visible_ns = seen_ns
                                break
                            last_without_page_ns = seen_ns
                        time.sleep(.25)
                finally:
                    if child.poll() is None:
                        stop_trial(child)
                    if child.stdin is not None:
                        child.stdin.close()
                assert child.returncode == 0
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.request_observer = None
            fixture.LocalOllama.compatibility_reasoning = None
        observer.retain(args.trial / "model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
        assert not thread.is_alive()

    assert native_snapshot(workspace) == initial_native
    counts, deferrals, pages = assessment_state(workspace)
    partial = {"counts": counts, "deferrals": deferrals, "pages": pages,
               "last_without_page_ns": last_without_page_ns, "first_visible_ns": first_visible_ns}
    (args.trial / "stop-state.json").write_text(json.dumps(partial, indent=2) + "\n")
    assert counts == [52, 53] and deferrals == 1 and pages
    assert first_visible_ns is not None and pages[0][2:] == (0, 2)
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
    synthesis = [record for record, _, stage, answer in verified_choices(observer.records, candidate, base, defer=True)
                 if "extended_synthesis" in answer and stage["review_pass"] == 2
                 and stage["integrated_rationales"] == 0]
    assert len(synthesis) == 1
    synth_offer_ns = synthesis[0]["request_elapsed_ns"]
    assert clocks[-1] <= synth_offer_ns <= first_visible_ns
    final_projection = projection_receipt(workspace, require_current=False, verify_current_rows=True)
    result = {"native_base": base, "candidate": candidate,
              "first_synthesis_offer_ns": synth_offer_ns, "first_synthesis_visible_ns": first_visible_ns,
              "last_without_synthesis_ns": last_without_page_ns, "synthesis_pages_at_stop": len(pages),
              "final_projection": final_projection, "observer_started_ns": observer.started_ns, "events": events, "request_elapsed_ns": clocks, "offer_span_ns": clocks[-1] - clocks[0],
              "assessment_rows_sha256":table_hash,"assessment_semantic_sha256":semantic_hash,"initial_counts":[52,46],"final_counts":[52,53],
              "native_rows": len(initial_native[0]), "initial_projection": cut,
              "binary_sha256": digest(binary.read_bytes())}
    print(json.dumps(result, sort_keys=True), flush=True)
    (args.trial / "result.json").write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()
