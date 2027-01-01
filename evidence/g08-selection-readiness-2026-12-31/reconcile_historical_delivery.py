"""Reopen matched delivery outputs and verify their identity and stopping receipts."""
from collections import Counter
import json
from pathlib import Path
import sys
import zipfile

import delivery
from audit_trace import reduction
from continue_historical_delivery import sample
from verify_refresh_archive import extract, projection_suffix


def first_visible(arm):
    start = json.loads((arm / "start.json").read_text())["monotonic_ns"]
    sample_errors = 0
    accepted, first = [], {}
    for line in (arm / "boundary.jsonl").read_text().splitlines():
        record = json.loads(line)
        if "sample_busy_ns" in record:
            sample_errors += 1
            continue
        clock = record["knowledge_read_ns"] - start
        assert 0 <= record["start_ns"] - start
        assert record["start_ns"] <= record["workspace_read_ns"] <= record["knowledge_read_ns"]
        if accepted:
            assert accepted[-1][0] < clock and accepted[-1][1] <= record["position"]
        accepted.append((clock, record["position"]))
        for event, seen in (("first_frame", record["position"] > 0), ("seal", record["sealed"]),
                            ("verification", record["verification"] == [80, 1]),
                            ("first_freshness", record["observed_sources"] > 0),
                            ("publication", record["publication"] == 1),
                            ("applied", record["state"] == 2)):
            if seen:
                first.setdefault(event, clock)
    return dict(first_visible_upper_ns=first, count=len(accepted), busy_samples=sample_errors)


if __name__ == "__main__":
    pending, produced, report = (Path(arg).resolve() for arg in sys.argv[1:4])
    assert delivery.digest(pending) == "925b4fcd7013c27bb713a01b021f0b80d2d254179e1140fa43bab8231767b65d"
    assert delivery.digest(produced) == sys.argv[4]
    with zipfile.ZipFile(pending) as archive:
        assert archive.testzip() is None
        initial = extract(archive, "native/workspace/", report / "starting-cut")
    delivery.MID = bytes.fromhex("eb57f41c48e735986d3fc6efe87180735285e578e34e95563f5d5ee1ca62aa5f")
    delivery.SEAL = bytes.fromhex("8f35938fd8398f97dab9670ca44ea9b3904b057d6466d8d1fdf990c49995ef8f")
    delivery.OP = bytes.fromhex("b6ffd60d0dae8d4164f6cd93f8897db1cea27a1105b0ca307aec1467b9f5f884")
    delivery.sample = sample
    original_files = delivery.inventory(initial)
    corpus = delivery.native_snapshot(initial)
    before = delivery.readback(initial, corpus)
    assert before["projection"]["head"] == 18109 and before["projection"]["current_rows_verified"]
    assert before["boundary"]["state"] == 1 and not before["publication"] and not before["proof"]
    checks = {}
    with zipfile.ZipFile(produced) as archive:
        assert archive.testzip() is None
        assert json.loads(archive.read("authenticated-entry.json"))["files"] == original_files
        for label in ("control", "profiled"):
            folder = extract(archive, f"{label}/", report / "stopped")
            end = delivery.readback(folder / "workspace", corpus)
            assert json.loads((folder / "entry.json").read_text())["files"] == original_files
            old = json.loads((folder / "independent-stopped.json").read_text())
            assert json.loads(json.dumps(end["boundary"]["verification"])) == old["boundary"]["verification"]
            for key in ("state", "position", "observed_sources", "sealed", "publication"):
                assert end["boundary"][key] == old["boundary"][key]
            stop = json.loads((folder / "stop.json").read_text())
            assert stop["returncode"] == 0 and stop["stop_failure"] is None
            raw = (folder / "continued.log").read_text(errors="replace").splitlines()
            assert not any(term in line for term in ("ERROR: AddressSanitizer", "LeakSanitizer", "runtime error:") for line in raw)
            transport = json.loads((folder / "model-transcript.json").read_text())["records"]
            checks[label] = dict(native=end, suffix=projection_suffix(folder / "workspace", before["projection"], end["projection"]),
                                 stop=stop, writer_timings=reduction(raw), sampled=first_visible(folder),
                                 model_stage_counts=Counter(row["stage"] for row in transport))
    delivery.save(report / "independent-deferred-delivery-readback.json", checks)
