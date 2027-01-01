"""Bounded native delivery replay using fresh copies of one authenticated cut."""
from collections import Counter
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import time
from types import SimpleNamespace
import zipfile

from g08_full_synthesis_readback import arm_report, open_db, typed_digest
import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import deferred_restart_choice
from r2_cognitive_layout_fixture import activate_environment, projection_receipt
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation

RAW = "88dcf6cb7cc19fdf68a62de25ec698a773900c469598c4956776d6961a53e77a"
MID = bytes.fromhex("ffe45d1ef586b8e6f02915e1a0d4df4c258fa6665ccb8ecd1cd2e0387c80cfbf")
SEAL = bytes.fromhex("9afcfd02302b5d7435cad336898a865cdf5a21691c27fe21feef21ba228b11f1")
OP = bytes.fromhex("3a70b47518e34b156d3052f61fc0ff15b7d358c8fb102e6549aea1f726694c8b")
BOUND_SECONDS = 180

def digest(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()

def inventory(path):
    return {str(p.relative_to(path)): digest(p) for p in sorted(path.rglob("*")) if p.is_file()}

def save(path, value):
    path.write_text(json.dumps(value, sort_keys=True, indent=2,
                    default=lambda v: v.hex() if isinstance(v, bytes) else str(v)) + "\n")

def sample(work):
    with ExitStack() as stack:
        ws = stack.enter_context(open_db(work / "cognitive-workspace.db"))
        dst = stack.enter_context(open_db(work / "cognitive-prepared/knowledge.db"))
        start = time.monotonic_ns()
        state, = ws.execute("SELECT state FROM ci_extended_decision_v1 WHERE receipt=135 AND operation=?", (OP,)).fetchone()
        ws_visible = time.monotonic_ns()
        dst.execute("BEGIN")
        position, seal = dst.execute("SELECT position,seal FROM ci_extended_manifest_v1 WHERE id=?", (MID,)).fetchone()
        verification = dst.execute("SELECT position,verified FROM ci_extended_verify_v1 WHERE manifest=?", (MID,)).fetchone()
        observations, = dst.execute("SELECT count(*) FROM ci_extended_delivery_source_v1 WHERE manifest=?", (MID,)).fetchone()
        publication, = dst.execute("SELECT count(*) FROM ci_extended_result_v1 WHERE manifest=? AND operation=?", (MID, OP)).fetchone()
        return dict(start_ns=start, workspace_read_ns=ws_visible, knowledge_read_ns=time.monotonic_ns(),
                    state=state, position=position, sealed=seal == SEAL, verification=verification,
                    observed_sources=observations, publication=publication)

def readback(work, initial_native, *, entry=False):
    projection = projection_receipt(work, require_current=entry, verify_current_rows=True)
    assert native_snapshot(work) == initial_native and len(initial_native[0]) == 4230
    databases = sorted(work.rglob("*.db"))
    assert len(databases) == 9
    for path in databases:
        with open_db(path) as db:
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)], path
            assert db.execute("PRAGMA foreign_key_check").fetchall() == [], path
    with ExitStack() as stack:
        ws = stack.enter_context(open_db(work / "cognitive-workspace.db"))
        dst = stack.enter_context(open_db(work / "cognitive-prepared/knowledge.db"))
        identity = ws.execute("SELECT workspace,receipt,manifest,seal,operation,state "
                              "FROM ci_extended_decision_v1 WHERE receipt=135").fetchone()
        assert identity[1:5] == (135, MID, SEAL, OP)
        assert ws.execute("SELECT thread,version FROM ci_concept_reasoning WHERE id=135").fetchall() == [(1, 136)]
        assert ws.execute("SELECT position,seal FROM ci_extended_manifest_v1 WHERE id=?", (MID,)).fetchall() == [(80, SEAL)]
        assert ws.execute("SELECT position,verified FROM ci_extended_verify_v1 WHERE manifest=?", (MID,)).fetchall() == [(80, 1)]
        query = "SELECT * FROM ci_extended_frame_v1 WHERE manifest=? ORDER BY position"
        origin = ws.execute(query, (MID,)).fetchall()
        target = dst.execute(query, (MID,)).fetchall()
        assert len(origin) == 80 and target == origin[:len(target)]
        assert [f[1] for f in target] == list(range(1, len(target) + 1))
        boundary = sample(work)
        assert boundary["position"] == len(target)
        semantic = dst.execute("SELECT workspace,receipt,manifest,seal,operation,thread,version,slots "
                               "FROM ci_extended_result_v1 WHERE manifest=?", (MID,)).fetchall()
        proofs = dst.execute("SELECT serial,sources,chain,proof FROM ci_extended_delivery_proof_v1 WHERE manifest=?", (MID,)).fetchall()
        if semantic:
            result, = semantic
            assert result[:5] == identity[:5] and result[5:7] == (1, 136)
            wire = result[7]
            count = int.from_bytes(wire[:8], "big")
            assert 1 <= count <= 3 and len(wire) == 8 + 96 * count
            reasoning = ws.execute("SELECT generation,native_id,observation,revision,digest "
                                   "FROM ci_concept_reasoning_source WHERE receipt=135 ORDER BY slot").fetchall()
            assert len(reasoning) == count
            for i, (generation, native_id, observation, revision, digest_value) in enumerate(reasoning):
                row = wire[8 + 96*i:8 + 96*(i+1)]
                assert row[:16] == generation and row[64:] == digest_value
                assert tuple(int.from_bytes(row[j:j+8], "big") for j in (24, 32, 40)) == (
                    native_id, observation, revision)
            assert boundary["verification"] == (80, 1) and boundary["sealed"]
            observations = dst.execute("SELECT position,observation,revision,digest "
                                       "FROM ci_extended_delivery_source_v1 WHERE manifest=? ORDER BY position", (MID,)).fetchall()
            serial, sources, chain, proof = proofs[0]
            assert len(proofs) == 1 and sources == len(observations) == 53
            assert [x[0] for x in observations] == [f[1] for f in target if f[2] == 1]
            replay = OP
            for pos, observation, revision, digest_value in observations:
                assert observation >= revision > 0 and len(digest_value) == 32
                # Source frame v1 digest is the length-independent stored wire trailer.
                frame = target[pos - 1]
                replay = typed_digest(b"R2-CI-delivery-source-v1", replay, frame[-1][-32:],
                                      pos, observation, digest_value)
            assert chain == replay and proof == typed_digest(b"R2-CI-delivery-proof-v1", OP, MID, serial, sources, chain)
            assert dst.execute("SELECT serial FROM ci_extended_delivery_epoch_v1 WHERE manifest=?", (MID,)).fetchall() == [(serial,)]
        else:
            assert not proofs and identity[5] != 2
        if entry:
            assert projection["head"] == projection["acknowledged"] == projection["applied"] == 13871
            assert identity[5] == 1 and len(target) == 6 and not boundary["sealed"]
            assert boundary["verification"] is None and not boundary["observed_sources"] and not semantic
        return {"projection": projection, "boundary": boundary, "publication": semantic, "proof": proofs,
                "integrity_fk_pairs": len(databases)}

def authenticate(raw, directory, evidence):
    assert raw.stat().st_size == 16464748 and digest(raw) == RAW
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        prior = json.loads(archive.read("control-2/result.json"))
        base = prior["native_base"]
        report, native = arm_report(archive, "control-2", directory, base)
    assert report["effective_transport_sha256"] == "e805db34594de9f4f4f64ff06c57fe8818507ed211bffdda2b969b106bea7b83"
    assert report["assessment_rows_sha256"] == "cb34a3ed744825b8b1b23567fae02f4f1935a26e1fd24f4678e4e9a9aba85706"
    assert report["page"]["synthesis_chain"] == "47f1979df47b71b40d9701143b2059100f4bd76adf29d331277779b442af55c8"
    work = directory / "control-2/workspace"
    verified = readback(work, native, entry=True)
    hashes = inventory(work)
    save(evidence / "authenticated-input.json", dict(original_report=report, readback=verified, files=hashes))
    return work, hashes, native, base, prior["candidate"]

def profile(path):
    totals = {}
    actual = Counter()
    for line in path.read_text(errors="replace").splitlines():
        if not line.startswith("G08_OWNER "):
            continue
        _, name, depth, semantic, resume, receipt, start, wall, cpu, nested_wall, nested_cpu = line.split()
        depth, semantic, resume, receipt, start, wall, cpu, nested_wall, nested_cpu = map(
            int, (depth, semantic, resume, receipt, start, wall, cpu, nested_wall, nested_cpu))
        assert wall >= nested_wall and cpu >= nested_cpu
        stage = totals.setdefault(name, Counter())
        stage.update(dict(calls=1, inclusive_wall_ns=wall, inclusive_cpu_ns=cpu,
                          exclusive_wall_ns=wall-nested_wall, exclusive_cpu_ns=cpu-nested_cpu))
        if depth == 0:
            actual[(receipt, semantic, resume)] += 1
    return totals, [[*k, n] for k, n in sorted(actual.items())]

def run(source, original, hashes, native, base, candidate, trial):
    trial.mkdir()
    work = trial / "workspace"
    binary = fixture.compile_core(trial, source_root=source, accelerate_reflection=False,
                                  prepared_layout=True, accelerate_cognitive_model=True)
    shutil.copytree(original, work, dirs_exist_ok=True)
    assert inventory(work) == hashes
    save(trial / "entry.json", dict(files=hashes, binary_sha256=digest(binary)))
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    server, thread = fixture.serve()
    log = trial / "continued.log"
    child = None
    endpoint, stop_failure = "deadline", None
    try:
        env = fixture.runtime_environment(work, f"http://127.0.0.1:{server.server_port}", 8192)
        activate_environment(env, "four-file")
        with model_controls(SimpleNamespace(feedback_revision=True)):
            with fixture.LocalOllama.lock:
                fixture.LocalOllama.request_observer = observer
                fixture.LocalOllama.compatibility_reasoning = lambda payload: deferred_restart_choice(
                    payload, candidate, base, before_restart=False)
            with log.open("w") as stream, (trial / "boundary.jsonl").open("w", buffering=1) as samples:
                start = time.monotonic_ns()
                save(trial / "start.json", {"monotonic_ns": start, "bound_seconds": BOUND_SECONDS})
                child = subprocess.Popen([str(binary)], cwd=work, env=env, stdin=subprocess.PIPE,
                                         stdout=stream, stderr=subprocess.STDOUT, text=True)
                try:
                    while time.monotonic_ns() - start < BOUND_SECONDS * 10**9:
                        if child.poll() is not None:
                            endpoint = "early-native-exit"
                            break
                        try:
                            data = sample(work)
                            samples.write(json.dumps(data) + "\n")
                            if data["publication"] and data["state"] == 2:
                                endpoint = "observed-publication-and-applied"
                                break
                        except sqlite3.OperationalError as error:
                            if not ("locked" in str(error).lower() or "busy" in str(error).lower()):
                                raise
                            samples.write(json.dumps({"sample_busy_ns": time.monotonic_ns(), "error": str(error)}) + "\n")
                        time.sleep(.5)
                finally:
                    if child.poll() is None:
                        try:
                            stop_trial(child)
                        except Exception as error:
                            stop_failure = repr(error)
                            if child.poll() is None:
                                child.kill()
                                child.wait()
                    if child.stdin is not None:
                        child.stdin.close()
                    save(trial / "stop.json", dict(endpoint=endpoint, returncode=child.returncode,
                         stop_failure=stop_failure, end_ns=time.monotonic_ns()))
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.request_observer = None
            fixture.LocalOllama.compatibility_reasoning = None
        observer.retain(trial / "model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
        assert not thread.is_alive()
    totals, outcomes = profile(log)
    scheduler = [line for line in log.read_text(errors="replace").splitlines() if "[R2 Prepared Scheduler]" in line]
    admitted = [line for line in log.read_text(errors="replace").splitlines() if line.startswith("G08_ADMITTED ")]
    save(trial / "timing.json", dict(scopes=totals, receipt_semantic_resume_calls=outcomes,
                                    scheduler=scheduler, extended_units=len(admitted)))
    save(trial / "independent-stopped.json", readback(work, native))
    assert child.returncode == 0 and stop_failure is None
    assert not any(t in log.read_text(errors="replace") for t in
                   ("ERROR: AddressSanitizer", "runtime error:", "LeakSanitizer"))
    assert scheduler

if __name__ == "__main__":
    raw, scratch, control, instrumented = map(lambda value: Path(value).resolve(), sys.argv[1:])
    evidence = scratch / "evidence"
    original, hashes, native, base, candidate = authenticate(raw, scratch / "input", evidence)
    failures = 0
    for label, source in (("control", control), ("profiled", instrumented)):
        trial = evidence / label
        try:
            run(source, original, hashes, native, base, candidate, trial)
        except Exception:
            import traceback
            (trial / "driver-failure.txt").write_text(traceback.format_exc())
            failures += 1
    save(evidence / "completed.json", {"failed_arms": failures, "original_preserved": inventory(original) == hashes})
    sys.exit(bool(failures or inventory(original) != hashes))
