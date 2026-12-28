import hashlib, io, json, os, shutil, sqlite3, subprocess, tarfile, time, zipfile
from contextlib import closing
from pathlib import Path
from types import SimpleNamespace

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import await_condition, native_snapshot
from r2_cognitive_host_review import review_choice, verified_choices
from r2_cognitive_layout_fixture import activate_environment, projection_receipt, projection_quiet
from r2_cognitive_mixed_adoption_matrix import model_controls
from r2_cognitive_mixed_extended import extended_status, semantic_path
from r2_cognitive_mixed_workload import stop_trial
from r2_cognitive_model_observation import ModelObservation

root = Path.cwd()
raw = (root / "original.zip").read_bytes()
assert len(raw) == 9279828
assert hashlib.sha256(raw).hexdigest() == "563b0c9a39670732a50dbb17f307e910715e74af78f7127cbd17203128d40104"
with zipfile.ZipFile(io.BytesIO(raw)) as source:
    assert source.testzip() is None and source.namelist() == ["matched.tar.xz"]
    inner = source.read("matched.tar.xz")
assert hashlib.sha256(inner).hexdigest() == "5bf8932d21113df33331e3ef48a0ce4b780884a9ad9346dfee99fd652e5b481e"
origin = root / "original"
with tarfile.open(fileobj=io.BytesIO(inner), mode="r:xz") as source:
    source.extractall(origin, filter="data")
assert (origin / "revision").read_text().strip() == "64adc3a056ea87445b81c02b06b4899c7a3501bf"
assert (origin / "exit-status").read_text().strip() == "1"
run = origin / "matched" / "run"
native_base = json.loads((run / "common-6" / "common.json").read_text())["bootstrap"]["native_base"]
original_workspace = run / "full-review" / "four-file" / "workspace"
layout = "four-file"

os.environ["R2_TEST_COGNITIVE"] = "1"
trial = root / "continuation"
trial.mkdir()
binary = fixture.compile_core(trial, accelerate_reflection=False, prepared_layout=True,
                              accelerate_cognitive_model=True)
workspace = trial / "workspace"
shutil.copytree(original_workspace, workspace, dirs_exist_ok=True)
log = trial / "continued.log"

def counts():
    with closing(sqlite3.connect(semantic_path(workspace, "workspace", layout).as_uri() + "?mode=ro", uri=True,
                                 timeout=.5)) as owner:
        owner.execute("BEGIN")
        return [owner.execute(f"SELECT count(*) FROM {table}").fetchone()[0] for table in
                ("ci_extended_assessment", "ci_extended_synthesis", "ci_extended_deferred_v1")]

def workspace_stage():
    path = semantic_path(workspace, "workspace", layout)
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True, timeout=.5)) as db:
        db.execute("BEGIN")
        stage = db.execute("SELECT position, seal IS NOT NULL FROM ci_extended_manifest_v1").fetchall()
        verify = db.execute("SELECT position, verified FROM ci_extended_verify_v1").fetchall()
        return {"stage": stage, "verify": verify}

def knowledge_stage():
    path = semantic_path(workspace, "knowledge", layout)
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True, timeout=.5)) as db:
        db.execute("BEGIN")
        (frame,), = {(row[2],) for row in db.execute("PRAGMA foreign_key_list(ci_extended_delivery_source_v1)")}
        assert frame in ("ci_extended_frame_v1", "r2i_ci_extended_frame_v1")
        prefix = frame.removesuffix("ci_extended_frame_v1")
        manifests = db.execute(f"SELECT position, seal IS NOT NULL FROM {prefix}ci_extended_manifest_v1").fetchall()
        verification = db.execute(f"SELECT position, verified FROM {prefix}ci_extended_verify_v1").fetchall()
        proof = db.execute("SELECT serial, sources FROM ci_extended_delivery_proof_v1").fetchall()
        return {"manifest": manifests, "verification": verification, "receipts": proof}

def write_json(name, value):
    (trial / name).write_text(json.dumps(value, sort_keys=True, indent=2) + "\n")

initial = native_snapshot(workspace)
assert len(initial[0]) == 4230
assert counts() == [53, 27, 0] and extended_status(workspace, layout, allow_unstarted=True) == (0, 0, 0)
cut = projection_receipt(workspace, verify_current_rows=True)
assert cut["acknowledged"] == cut["applied"] == cut["head"] == 9395
initial_stage = workspace_stage()
assert initial_stage == {"stage": [(80, 1)], "verify": [(77, 0)]}, initial_stage
with closing(sqlite3.connect(semantic_path(workspace, "knowledge", layout).as_uri() + "?mode=ro", uri=True)) as owner:
    ((candidate,),) = owner.execute(
        "SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
write_json("start.json", {"original_artifact": 18011299775, "initial_counts": [53, 27, 0],
                          "native_rows": len(initial[0]), "init_cut": cut,
                          "binary_sha256": hashlib.file_digest(binary.open("rb"), "sha256").hexdigest(),
                          "sanitizer": os.environ["R2_TEST_SANITIZERS"] == "1"})

observer = ModelObservation(fixture.CONVERSATION_OPENING)
observer.set_phase("restart_process")
write_json("model-clock.json", {"started_monotonic_ns": observer.started_ns})
samples = []
server, thread = fixture.serve()
try:
    env = fixture.runtime_environment(workspace, f"http://127.0.0.1:{server.server_port}", 8192)
    activate_environment(env, layout)
    env["R2_COGNITIVE_SCHEDULER_TRACE"] = "1"
    with model_controls(SimpleNamespace(feedback_revision=True)):
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.request_observer = observer
            fixture.LocalOllama.compatibility_reasoning = lambda payload: review_choice(payload, candidate, native_base)
        with log.open("w") as output:
            child = subprocess.Popen([str(binary)], cwd=workspace, env=env, stdin=subprocess.PIPE,
                                     stdout=output, stderr=subprocess.STDOUT, text=True)
            start = time.monotonic()
            terminal = False
            try:
                await_condition(child, log, lambda: "R2-3PO ONLINE" in log.read_text(errors="replace"))
                while child.poll() is None and time.monotonic() - start < 660:
                    try:
                        native_counts = counts()
                        status = extended_status(workspace, layout, allow_unstarted=True)
                        stage = workspace_stage()
                        knowledge = knowledge_stage()
                    except sqlite3.OperationalError as error:
                        if "locked" not in str(error).lower():
                            raise
                        time.sleep(1)
                        continue
                    if not samples or (native_counts, list(status), stage, knowledge) != (samples[-1]["counts"], samples[-1]["status"], samples[-1]["stage"], samples[-1]["knowledge"]):
                        row = {"elapsed_seconds":time.monotonic()-start, "counts":native_counts, "status":list(status), "stage":stage, "knowledge":knowledge}
                        samples.append(row)
                        write_json("progress.json", samples)
                        print(json.dumps(row), flush=True)
                    if status == (2, 1, 53) and projection_quiet(workspace):
                        terminal = True
                        break
                    time.sleep(2)
            finally:
                if child.poll() is None:
                    stop_trial(child)
                if child.stdin is not None:
                    child.stdin.close()
            assert child.returncode == 0, child.returncode
finally:
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.request_observer = None
        fixture.LocalOllama.compatibility_reasoning = None
    observer.retain(trial / "model-transcript.json")
    server.shutdown()
    server.server_close()
    thread.join(5)
    assert not thread.is_alive()

final_native = native_snapshot(workspace)
assert final_native == initial
final_counts = counts()
final_status = extended_status(workspace, layout, allow_unstarted=True)
final_cut = projection_receipt(workspace, verify_current_rows=True)
assert final_cut["acknowledged"] == final_cut["applied"] == final_cut["head"]
db_checks = {}
for path in sorted(workspace.glob("**/*.db")):
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)], path
        assert db.execute("PRAGMA foreign_key_check").fetchall() == [], path
        db_checks[str(path.relative_to(workspace))] = True

verified = list(verified_choices(observer.records, candidate, native_base, defer=False))
observed = {"assessment":0, "synthesis":0,"adoption":0}
for _, _, _, answer in verified:
    for target, key in (("assessment", "extended_review"), ("synthesis", "extended_synthesis"), ("adoption", "knowledge")):
        observed[target] += int(key in answer)
res = {"native_rows":len(initial[0]),"native_unchanged":final_native==initial,"cut":final_cut,
       "counts":final_counts,"status":list(final_status),"matched_responses":observed,
       "integrity_and_fk":db_checks,"reached_live_terminal":terminal}
write_json("result.json", res)
print(json.dumps(res), flush=True)

final_stage = workspace_stage()
adoption, = [record for record, _, _, answer in verified if "knowledge" in answer]
res["initial_stage"] = initial_stage
res["final_stage"] = final_stage
res["adoption_transport_elapsed_seconds"] = adoption["request_elapsed_ns"] / 1_000_000_000
milestones = {
    "pending_decision": lambda row: row["status"][0] == 1,
    "knowledge_copy_first": lambda row: bool(row["knowledge"]["manifest"]),
    "knowledge_copy_sealed": lambda row: row["knowledge"]["manifest"] == [(80, 1)],
    "knowledge_verify_complete": lambda row: row["knowledge"]["verification"] == [(80, 1)],
    "first_source_receipt": lambda row: row["status"][2] > 0,
    "final_result_ack": lambda row: row["status"] == [2, 1, 53],
}
res["first_observed_milestones_seconds"] = {
    key: next((row["elapsed_seconds"] for row in samples if match(row)), None)
    for key, match in milestones.items()
}
assert all(v is not None for v in res["first_observed_milestones_seconds"].values())
print(json.dumps(res["first_observed_milestones_seconds"], sort_keys=True), flush=True)
write_json("result.json", res)
print(json.dumps({"initial_stage": initial_stage, "final_stage": final_stage,
                  "adoption_transport_elapsed_seconds": res["adoption_transport_elapsed_seconds"]}), flush=True)
assert terminal and final_counts == [53, 27, 0] and final_status == (2, 1, 53)
assert final_stage == {"stage": [(80, 1)], "verify": [(80, 1)]}, final_stage
assert observed == {"assessment": 0, "synthesis": 0, "adoption": 1}, observed
