"""Measure real restarted foreground and native-writer overlap from a common durable deferral."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
import hashlib
import io
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tarfile
import time
from types import SimpleNamespace
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode, inventory
from r2_cognitive_compatibility import await_condition, native_snapshot
from r2_cognitive_host_review import deferred_restart_choice, deferred_restart_snapshot, verified_choices
from r2_cognitive_layout_fixture import activate_environment, install_layout
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_extended import audit, seed_recall_pressure
from r2_cognitive_mixed_workload import append_corpus, stop_trial, timed_append
from r2_cognitive_model_observation import ModelObservation
from r2_cognitive_native_conversation_receipt import native_conversation_receipt
import r2_offline_conversation_integration as fixture

ROOT = Path("matched/run/common-6")
SAMPLE = .5
PHASE_BOUNDS = (240, 120)


def save(path, value):
    path.write_text(encode(value) + "\n")


def authenticate(raw, scratch):
    assert digest(raw) == "e65943843b926eb33d4e1f57059bcea180e643ab0a7d1c1c8c08301a9d254253"
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        inner = archive.read("matched.tar.xz")
    assert hashlib.sha256(inner).hexdigest() == "eb6159bd9f7e380855a9f7f45b648ba544f2d64f040dcd2faf5862dc764421e0"
    with tarfile.open(fileobj=io.BytesIO(inner)) as archive:
        members = [m for m in archive.getmembers() if m.name.startswith(f"{ROOT}/detached/")]
        archive.extractall(scratch, members, filter="data")
        common = json.load(archive.extractfile(str(ROOT / "common.json")))
    seed = scratch / ROOT / "detached"
    assert common["boundary"] == 6 and common["original_native_events"] == 54
    assert audit.verify_snapshot_manifest(seed) == common["manifest"]
    return seed, common


def play(process, root, work, log, phase, limit, deadline):
    with ThreadPoolExecutor(max_workers=1) as writer, (root/"writer-windows.jsonl").open("w", buffering=1) as output:
        for turn in range(limit):
            if turn and phase:
                time.sleep(.5)
            if time.monotonic() >= deadline or process.poll() is not None:
                break
            marker = f"Mixed adoption fixture pass {phase} turn {turn}"
            sent = time.monotonic()
            process.stdin.write("talk " + marker + "\n")
            process.stdin.flush()
            native_write = writer.submit(timed_append, work, turn + (2 if phase else 0), 1)
            try:
                await_condition(process, log, lambda: log.read_text(errors="replace").count("R2-3PO: " + fixture.REPLY) > turn,
                                timeout=max(.01, min(45, deadline-time.monotonic())))
                replied = time.monotonic()
            except AssertionError:
                replied = None
            receipt = native_write.result()
            output.write(json.dumps(dict(turn=turn, marker=marker, ids=sorted(receipt.ids), sent=sent, replied=replied,
                                         offered=receipt.offered, acquired=receipt.acquired, committed=receipt.committed)) + "\n")
            if replied is None:
                break


def run(root, binary, phase, native_base, generation):
    work = root / "workspace"
    log = root / "native.log"
    with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
        (candidate,), = db.execute("SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
    before, gen = native_snapshot(work)
    assert gen == generation
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    if phase:
        observer.set_phase("restart_process")
    server, thread = fixture.serve()
    endpoint = "bounded-observation"
    samples = root / "commit-samples.jsonl"
    try:
        env = fixture.runtime_environment(work, f"http://127.0.0.1:{server.server_port}", 8192)
        activate_environment(env, "four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)), log.open("w") as stream, samples.open("w", buffering=1) as out:
            fixture.LocalOllama.request_observer = observer
            fixture.LocalOllama.compatibility_reasoning = lambda payload: deferred_restart_choice(
                payload, candidate, native_base, before_restart=not phase)
            started = time.monotonic()
            deadline = started + PHASE_BOUNDS[phase]
            child = subprocess.Popen([str(binary)], cwd=work, env=env, stdin=subprocess.PIPE,
                                     stdout=stream, stderr=subprocess.STDOUT, text=True)
            try:
                await_condition(child, log, lambda: "R2-3PO ONLINE" in log.read_text(errors="replace"))
                play(child, root, work, log, phase, 32 if phase else 2, deadline)
                while time.monotonic() < deadline and child.poll() is None:
                    with closing(db_ro(work/"cognitive-workspace.db")) as db:
                        db.execute("BEGIN")
                        if phase:
                            row = db.execute("SELECT count(*) FROM ci_extended_assessment").fetchone()[0]
                            done = row >= 20
                        else:
                            row = deferred_restart_snapshot(db, 1, candidate, native_base, generation)
                            done = row is not None
                        out.write(json.dumps(dict(monotonic=time.monotonic(), progress=row)) + "\n")
                        if done:
                            endpoint = "four-further-durable-roots" if phase else "exact-durable-deferral"
                            if not phase:
                                save(root/"deferral.json", row)
                            break
                    time.sleep(SAMPLE)
            finally:
                if child.poll() is None:
                    try:
                        stop_trial(child)
                    finally:
                        if child.poll() is None:
                            child.kill()
                            child.wait()
                child.stdin.close()
    finally:
        fixture.LocalOllama.request_observer = None
        observer.retain(root/"model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
    after, gen = native_snapshot(work)
    assert gen == generation and all(after[k] == row for k, row in before.items())
    claims = list(verified_choices(observer.records, candidate, native_base, defer=True))
    cut = boundary(work)
    report = dict(endpoint=endpoint, exit=child.returncode, started_monotonic_ns=int(started*1e9),
                  observer_start_ns=observer.started_ns, binary_sha256=digest(binary),
                  original_rows=len(before), new_rows=len(after)-len(before), boundary=cut,
                  original_oracle_responses=len(claims), time_bound_s=PHASE_BOUNDS[phase])
    save(root/"result.json", report)
    print(root.name, encode(report), flush=True)
    assert child.returncode == 0 and "ERROR: AddressSanitizer" not in log.read_text(errors="replace")
    return endpoint


if __name__ == "__main__":
    root, raw, source, profile = (Path(arg).resolve() for arg in sys.argv[1:])
    seed, common = authenticate(raw, root)
    evidence = root / "evidence"
    evidence.mkdir()
    setup = evidence / "common-deferral"
    setup.mkdir()
    core = fixture.compile_core(setup, source_root=source, accelerate_reflection=False, prepared_layout=True,
                                accelerate_cognitive_model=True)
    work = setup / "workspace"
    work.rmdir()
    install_layout(seed, work, common["manifest"], "four-file", setup)
    assert native_conversation_receipt(work) == common["native_conversations"]
    original, generation = native_snapshot(work)
    assert len(original) == 54 and generation.hex() == common["original_generation"]
    base = common["bootstrap"]["native_base"]
    historical = append_corpus(work, "historical", 0, 4096)
    pressure = seed_recall_pressure(work)
    assert not historical.intersection(pressure) and len(native_snapshot(work)[0]) == 4162
    if run(setup, core, 0, base, generation) != "exact-durable-deferral":
        raise SystemExit("The exact common deferral did not become visible within the diagnostic setup bound")
    pin = inventory(work)
    save(evidence/"common-entry.json", pin)
    for label, tree in (("original", source), ("observed", profile)):
        arm = evidence/label
        arm.mkdir()
        binary = fixture.compile_core(arm, source_root=tree, accelerate_reflection=False, prepared_layout=True,
                                      accelerate_cognitive_model=True)
        copy = arm/"workspace"
        shutil.copytree(work, copy, dirs_exist_ok=True)
        assert inventory(copy) == pin
        with closing(db_ro(copy/"cognitive-workspace.db")) as db:
            db.execute("BEGIN")
            entry = json.loads((setup/"deferral.json").read_text())
            assert deferred_restart_snapshot(db, 1, entry["candidate"], base, generation) == entry
        run(arm, binary, 1, base, generation)
        assert inventory(work) == pin
