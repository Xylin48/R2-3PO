import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import sqlite3
import statistics
import zipfile

import r2_cognitive_mixed_adoption_matrix as original

root = Path(os.environ["RUNNER_TEMP"]) / "preview-readback"
pins = {"control": "46eae71a4760a7daeb4e247af809fb5140ec6532",
        "preview": "5b5cfbf148a7bd7fcd23face6babffe0d8f16742"}
orders = {"control-first": ["control", "preview"], "preview-first": ["preview", "control"]}
events = list(range(36, 44))
width = 1_000_000_000


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def read_arm(trial, reported, arm):
    archive = json.loads((trial / "model-transcript.json").read_text())["records"]
    assert [item["ordinal"] for item in archive] == list(range(len(archive)))
    clock = json.loads((trial / "scoped-clock.json").read_text())
    assessed = []
    for item in archive:
        if item["phase"] != "restart_process" or item["stage"] != "concept_reasoning" or item["response"] is None:
            continue
        payload = json.loads(item["request"]["messages"][-1]["content"]).get("extended_semantic_review")
        if payload and payload.get("review_pass") == 1 and payload.get("next_native_event") in events:
            assessed.append((payload["next_native_event"], item["ordinal"],
                             clock["started_ns"] + item["request_elapsed_ns"]))
    assert [event for event, _, _ in assessed] == events and assessed[-1][1] == clock["final_ordinal"]
    assert reported["source"] == pins[arm] and reported["arm"] == arm
    lines = (trial / "phase-1.log").read_text().splitlines()
    assert "[R2-3PO shut down.]" in lines

    def fields(prefix):
        return [{key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", line)}
                for line in lines if line.startswith(prefix)]

    writers = fields("[G08 Writer Stage]")
    dispatch = fields("[G08 Native Dispatch]")
    sleeps = fields("[G08 Scheduler Sleep]")
    assert writers and dispatch and sleeps
    elapsed = []
    preview_costs = []
    for window, ((a, _, begin), (b, _, end)) in zip(reported["windows"], zip(assessed, assessed[1:]), strict=True):
        assert (a, b, (end - begin) / width) == (window["from"], window["to"], window["elapsed_s"])
        elapsed.append((end - begin) / width)
        visits = [row for row in dispatch if begin <= row["begin"] < end]
        assert len(visits) == sum(lane["n"] for lane in window["lanes"].values())
        sleep_ms = sum(max(0, min(row["end"], end) - max(row["begin"], begin)) for row in sleeps) / 1e6
        assert abs(sleep_ms-window["sleep_ms"]) <= 0.000501
        for row in writers:
            if begin <= row["begin"] and row["end"] <= end and row["bounded"] and row["first"] > 0:
                assert row["staged"] <= row["previewed"] <= row["validated"]
                preview_costs.append(row["previewed"] - row["staged"])
    assert preview_costs and len(elapsed) == 7
    executable = trial / "r2-offline-conversation"
    with executable.open("rb") as stream:
        assert stream.read(4) == b"\x7fELF"
    assert sha(executable) == reported["binary_sha256"]
    workspace = trial / "workspace"
    native, generation = original.native_snapshot(workspace)
    assert len(native) == reported["native_count"] == 4230
    assert generation.hex() == reported["native_generation"]
    assert hashlib.sha256(repr(native).encode()).hexdigest() == reported["native_snapshot_sha256"]
    role_files = sorted(workspace.rglob("*.db"))
    assert len(role_files) >= 9
    for path in role_files:
        with sqlite3.connect(f"{path.as_uri()}?mode=ro", uri=True) as db:
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
    with sqlite3.connect(f"{(workspace/'cognitive-prepared'/'episodic.db').as_uri()}?mode=ro", uri=True) as source, sqlite3.connect(
            f"{(workspace/'cognitive-prepared'/'knowledge.db').as_uri()}?mode=ro", uri=True) as target:
        ack = source.execute("SELECT after_id,hex(digest) FROM r2_ci_projection_group_ack_v1 WHERE id=1").fetchone()
        applied = target.execute("SELECT after_id,hex(digest) FROM r2_ci_projection_group_target_v1 WHERE id=1").fetchone()
        head = source.execute("SELECT COALESCE(max(last),0) FROM r2_ci_projection_group_v1").fetchone()[0]
        producer = reported["projection"]
        assert (ack[0], applied[0], head) == (producer["acknowledged"], producer["applied"], producer["head"])
        assert (ack[1].lower(), applied[1].lower()) == (producer["ack_digest"], producer["applied_digest"])
        current = ack == applied and ack[0] == head
        if current:
            for table in ("ci_ref", "ci_owner_probe", "ci_source_revision"):
                assert source.execute(f"SELECT * FROM {table} ORDER BY 1,2,3").fetchall() == target.execute(
                    f"SELECT * FROM {table} ORDER BY 1,2,3").fetchall()
    effective_requests = [{"phase": x["phase"], "stage": x["stage"], "request": x["request"],
                           "response": x["response"]} for x in archive]
    return {"source": pins[arm], "native_sha256": reported["native_snapshot_sha256"],
            "producer_native_count": len(native), "projection": reported["projection"], "current_rows_checked": current,
            "native_integrity_checks": len(role_files), "binary_sha256": reported["binary_sha256"],
            "eligible_requests_sha256": hashlib.sha256(json.dumps(effective_requests, sort_keys=True).encode()).hexdigest(),
            "event_boundary_s": elapsed, "elapsed_s": sum(elapsed), "bounded_writes": len(preview_costs),
            "mean_preview_ns": statistics.mean(preview_costs), "common_manifest": reported["common_manifest"]}


metadata = json.loads((root / "artifacts.json").read_text())["artifacts"]
out = {}
for name, order in orders.items():
    records = [record for record in metadata if record["name"] == "deferred-early-preview-" + name]
    assert len(records) == 1
    record = records[0]
    bundle = root / f"{record['id']}.zip"
    assert bundle.stat().st_size == record["size_in_bytes"] and record["digest"] == "sha256:" + sha(bundle)
    extracted = root / name
    with zipfile.ZipFile(bundle) as archive:
        assert archive.testzip() is None
        for member in archive.namelist():
            path = PurePosixPath(member)
            assert not path.is_absolute() and ".." not in path.parts
        archive.extractall(extracted)
    pair = json.loads((extracted / "paired-report.json").read_text())
    assert pair["order"] == order
    results = {arm: read_arm(extracted / arm / "four-file", pair["reports"][arm], arm) for arm in order}
    control, preview = results["control"], results["preview"]
    assert control["common_manifest"] == preview["common_manifest"]
    out[name] = {"artifact": record["id"], "sha256": sha(bundle), "order": order, "worker": pair["worker"],
                 "arms": results, "matched_native_snapshot": control["native_sha256"] == preview["native_sha256"],
                 "matched_effective_requests": control["eligible_requests_sha256"] == preview["eligible_requests_sha256"],
                 "elapsed_ratio": preview["elapsed_s"] / control["elapsed_s"],
                 "preview_ratio": preview["mean_preview_ns"] / control["mean_preview_ns"]}
    print(json.dumps(out[name], sort_keys=True), flush=True)
(root / "independent-readback.json").write_text(json.dumps(out, indent=2, sort_keys=True) + "\n")
