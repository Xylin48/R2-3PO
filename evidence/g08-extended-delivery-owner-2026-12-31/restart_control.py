"""Reopen the actual applied-adoption cut with one pending projection group."""
from contextlib import ExitStack, closing
from pathlib import Path
from types import SimpleNamespace
import shutil
import subprocess
import sys
import time

import delivery
from archived_reader import verify_pending
from r2_cognitive_compatibility_common import projection_ro
from r2_cognitive_layout_fixture import load_manifest, read_group_tx
from r2_cognitive_prepared_cut_verification import RECEIPT

BOUND_SECONDS = 30
PENDING = 14417

def projection_group(work, after):
    root = work / "cognitive-prepared"
    manifest = load_manifest(root)
    with closing(projection_ro(root / "episodic.db")) as source:
        source.execute("BEGIN")
        group = read_group_tx(source, manifest.binding, after)
        assert group is not None and group.last == PENDING
        return group.digest

def replay(archive_cut, source, trial):
    original_native = delivery.native_snapshot(archive_cut)
    before = delivery.readback(archive_cut, original_native)
    assert before["boundary"]["state"] == 2
    assert before["projection"]["head"] == PENDING
    assert before["projection"]["applied"] == before["projection"]["acknowledged"] == PENDING-1
    pending = verify_pending(archive_cut, before["projection"])
    group_digest = projection_group(archive_cut, PENDING-1)
    original = delivery.inventory(archive_cut)
    trial.mkdir()
    binary = delivery.fixture.compile_core(trial, source_root=source, accelerate_reflection=False,
                                           prepared_layout=True, accelerate_cognitive_model=True)
    work = trial / "workspace"
    shutil.copytree(archive_cut, work, dirs_exist_ok=True)
    assert delivery.inventory(work) == original
    server, thread = delivery.fixture.serve()
    observer = delivery.ModelObservation(delivery.fixture.CONVERSATION_OPENING)
    observer.set_phase("restart_process")
    endpoint = "deadline"
    child = None
    try:
        env = delivery.fixture.runtime_environment(work, f"http://127.0.0.1:{server.server_port}", 8192)
        delivery.activate_environment(env, "four-file")
        with delivery.model_controls(SimpleNamespace(feedback_revision=True)):
            with delivery.fixture.LocalOllama.lock:
                delivery.fixture.LocalOllama.request_observer = observer
            with (trial/"continued.log").open("w") as log:
                start = time.monotonic_ns()
                child = subprocess.Popen([str(binary)], cwd=work, env=env, stdin=subprocess.PIPE,
                                         stdout=log, stderr=subprocess.STDOUT, text=True)
                try:
                    while time.monotonic_ns()-start < BOUND_SECONDS * 10**9 and child.poll() is None:
                        try:
                            with delivery.open_db(work/"cognitive-prepared/episodic.db") as episodic:
                                acknowledged, = episodic.execute(
                                    "SELECT after_id FROM r2_ci_projection_group_ack_v1 WHERE id=1").fetchone()
                        except delivery.sqlite3.OperationalError as error:
                            if not ("locked" in str(error).lower() or "busy" in str(error).lower()):
                                raise
                        else:
                            if acknowledged >= PENDING:
                                endpoint = "pending-projection-acknowledged"
                                break
                        time.sleep(.25)
                finally:
                    if child.poll() is None:
                        try:
                            delivery.stop_trial(child)
                        finally:
                            if child.poll() is None:
                                child.kill()
                                child.wait()
                    child.stdin.close()
                    delivery.save(trial/"stop.json", dict(endpoint=endpoint, returncode=child.returncode,
                                  bound_seconds=BOUND_SECONDS, elapsed_ns=time.monotonic_ns()-start))
    finally:
        with delivery.fixture.LocalOllama.lock:
            delivery.fixture.LocalOllama.request_observer = None
        observer.retain(trial/"model-transcript.json")
        server.shutdown()
        server.server_close()
        thread.join(5)
        assert not thread.is_alive()
    after = delivery.readback(work, original_native)
    with delivery.open_db(work/"cognitive-prepared/knowledge.db") as target:
        target_group = target.execute(
            f"SELECT digest FROM {RECEIPT} WHERE last=?", (PENDING,)).fetchall()
    report = dict(before=before, after=after, input_files=original, original_pending_group=pending,
                  original_group_digest=group_digest, target_group_receipt=target_group,
                  binary_sha256=delivery.digest(binary), same_original=delivery.inventory(archive_cut)==original,
                  requests=len(observer.records))
    delivery.save(trial/"restart-readback.json", report)
    assert child.returncode == 0 and endpoint == "pending-projection-acknowledged"
    assert after["projection"]["acknowledged"] >= PENDING
    assert target_group == [(group_digest,)]
    assert after["boundary"]["state"] == 2
    assert before["publication"] == after["publication"] and before["proof"] == after["proof"]
    assert report["same_original"]
    raw = (trial/"continued.log").read_text(errors="replace")
    assert not any(message in raw for message in ("ERROR: AddressSanitizer", "LeakSanitizer", "runtime error:"))

if __name__ == "__main__":
    replay(*map(lambda p: Path(p).resolve(), sys.argv[1:]))
