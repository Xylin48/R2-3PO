"""Compare actual core and SQLite counters in the retained V40 owner arms."""
from __future__ import annotations

import hashlib
import io
import json
from pathlib import Path
import sys
import tarfile
import zipfile

PINS = {
    "control": ("6773acfedebf25a64ce43ec0fa35838df887448f",
                "8cae6318b315f6c0e5133466364b56ef982c5565dac6558c7d03c2fb6ec9580f"),
    "candidate": ("5e438f36c70ee302065ee6bb2bdf84050f9849fd",
                  "adf8c7298f6d60ea72d62bd491df60e84b4d4be26db6213071ee41244fe4e22f"),
}

def read_arm(root: Path, arm: str, source: str, exact: dict, require_original_hash: bool) -> dict:
    archive = root / f"{arm}.zip"
    digest = hashlib.file_digest(archive.open("rb"), "sha256").hexdigest()
    if require_original_hash:
        assert digest == PINS[arm][1], (arm, digest)
    with zipfile.ZipFile(archive) as z:
        assert z.namelist() == ["prepared-owner-v40.tar.xz"]
        data = z.read("prepared-owner-v40.tar.xz")
    assert hashlib.sha256(data).hexdigest() == exact["inner_sha256"]
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:xz") as payload:
        def read(basename: str) -> bytes:
            member, = [m for m in payload.getmembers() if m.isfile() and
                       m.name.rsplit("/", 1)[-1] == basename]
            with payload.extractfile(member) as record:
                return record.read()

        assert read("candidate").decode().strip() == source == exact["source"]
        assert int(read("exit-status")) == exact["exit_status"]
        report = json.loads(read("workload-progress.json"))
    config = dict(report["configuration"])
    config.pop("output_dir", None)
    assert config == exact["configuration"]
    trial, = [r for r in report["results"] if r["physical_layout"] == "four-file"]
    ack = trial["live_drain"]["cohorts"]["historical"]["last_acknowledged"]
    assert ack == exact["historical_live_ack"]
    stage = exact["shutdown"][-1]
    lanes = {lane: {**v, "mean_ms": (v["dispatch_ns"] / v["visits"] / 1e6 if v["visits"] else None)}
             for lane, v in stage["lanes"].items()}
    return {
        "source": source, "archive_sha256": digest, "actual_exit": exact["exit_status"],
        "historical_live_ack": ack, "work_ms": stage["scheduler"]["work_ms"],
        "checkpoints": stage["service"]["checkpoints"], "lanes": lanes,
        "original_resource_snapshot": trial["resources"],
        "original_foreground_resource_slice": trial["foreground_resource_delta"],
        "original_foreground_latency": trial["latency"],
        "sqlite_profiles": trial["sqlite_profiles"],
        "sqlite_contention": trial["sqlite_contention"],
        "scheduler_aux": trial["scheduler_aux"],
    }

def main() -> None:
    root = Path(sys.argv[1]).resolve()
    exact = json.loads((root / "independent-owner-comparison.json").read_text())
    cross_worker_original = len(sys.argv) > 2 and sys.argv[2] == "--original"
    arms = {name: read_arm(root, name, pin[0], exact[name], cross_worker_original)
            for name, pin in PINS.items()}
    result = {"inputs": "independent native readback and hashed original V40 payloads",
              "cross_worker_original": cross_worker_original, **arms}
    print(json.dumps(result, indent=2, sort_keys=True, allow_nan=False))

if __name__ == "__main__":
    main()
