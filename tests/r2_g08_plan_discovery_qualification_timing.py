#!/usr/bin/env python3
"""Compare new original G08 runs against retained timing."""
import hashlib
import io
import json
from pathlib import Path
import statistics
import sqlite3
import tempfile
from contextlib import closing
import sys
import tarfile
import zipfile
from collections import defaultdict

from r2_cognitive_host_review import verified_choices

def metrics(stamps):
    stamps = sorted(set(stamps))
    intervals = [b-a for a,b in zip(stamps,stamps[1:])]
    return {"offers":len(stamps),"first_ns":stamps[0],"last_ns":stamps[-1],
            "median_gap_ns":statistics.median(intervals) if intervals else None,
            "longest_gap_ns":max(intervals) if intervals else None}

def native_stages(archive, scenario):
    prefix = f"matched/run/{scenario}-review/four-file/workspace/"
    roles = {
        "workspace": "cognitive-workspace.db",
        "knowledge": "cognitive-prepared/knowledge.db",
    }
    state = {}
    with tempfile.TemporaryDirectory(prefix="g08-original-stage-") as area:
        root = Path(area)
        for role, relative in roles.items():
            basename = prefix + relative
            paths = [basename + extension for extension in ("", "-wal", "-shm", "-journal")]
            names = set(archive.getnames())
            assert basename in names
            members = [archive.getmember(name) for name in paths if name in names]
            assert all(member.isfile() for member in members)
            archive.extractall(root, members=members, filter="data")
            with closing(sqlite3.connect(root / basename)) as db:
                assert db.execute("PRAGMA quick_check").fetchall() == [("ok",)]
                assert db.execute("PRAGMA foreign_key_check").fetchall() == []
                db.execute("BEGIN")
                if role == "workspace":
                    owner = ""
                else:
                    (frame,), = {(row[2],) for row in db.execute("PRAGMA foreign_key_list(ci_extended_delivery_source_v1)")}
                    assert frame in ("ci_extended_frame_v1", "r2i_ci_extended_frame_v1")
                    owner = frame.removesuffix("ci_extended_frame_v1")
                state[role] = {
                    "manifest": db.execute(f"SELECT hex(id),position,seal IS NOT NULL FROM {owner}ci_extended_manifest_v1").fetchall(),
                    "verified": db.execute(f"SELECT hex(manifest),position,verified FROM {owner}ci_extended_verify_v1").fetchall(),
                    "had_rollback_journal": basename+"-journal" in names,
                }
    return state

def inspect(folder, scenario, source):
    receipt = json.loads((folder / "original-matrix.json").read_text())
    artifact = receipt["id"]
    assert type(artifact) is int and artifact > 0
    exact = json.loads((folder / f"{artifact}-readback.json").read_text())
    assert receipt["source"] == source and receipt["scenario"] == scenario + "-review"
    assert receipt["inner"] == exact["inner"] and receipt["exit"] == exact["exit"]
    orig = (folder / "raw" / f'{receipt["id"]}.zip').read_bytes()
    assert len(orig) == receipt["size"]
    assert hashlib.sha256(orig).hexdigest() == receipt["sha"]
    with zipfile.ZipFile(io.BytesIO(orig)) as z:
        assert z.testzip() is None and z.namelist()==["matched.tar.xz"]
        inner=z.read("matched.tar.xz")
    assert hashlib.sha256(inner).hexdigest()==exact["inner"]
    result={}
    with tarfile.open(fileobj=io.BytesIO(inner)) as tar:
        def read(path):
            with tar.extractfile(path) as item:
                return item.read()
        assert read("revision").decode().strip()==source
        assert int(read("exit-status"))==exact["exit"]
        terminal = native_stages(tar, scenario)
        common=json.loads(read("matched/run/common-6/common.json"))
        native_base=common["bootstrap"]["native_base"]
        for layout in ("one-file","three-file","four-file"):
            trace=json.loads(read(f"matched/run/{scenario}-review/{layout}/model-transcript.json"))
            records=trace["records"] if isinstance(trace,dict) else trace
            ids=set()
            for r in records:
                if r["stage"]!="concept_reasoning":
                    continue
                try:
                    request=json.loads(r["request"]["messages"][-1]["content"])
                except (KeyError,TypeError,ValueError):
                    continue
                if isinstance(request,dict) and isinstance(request.get("extended_semantic_review"),dict):
                    ids.add(request.get("candidate"))
            assert len(ids) < 2
            candidate = next(iter(ids), None)
            groups=defaultdict(list)
            choices = verified_choices(records,candidate,native_base,defer=scenario=="deferred") if candidate is not None else ()
            for r, request, stage, answer in choices:
                prefix=f"{r['phase']}/pass-{stage['review_pass']}/"
                if "extended_review" in answer:
                    key="defer" if answer["extended_review"]["kind"]=="defer" else "assessment"
                elif answer.get("extended_retry") is True:
                    key="retry"
                elif "extended_synthesis" in answer:
                    key="synthesis"
                elif "knowledge" in answer:
                    key="adoption"
                else:
                    continue
                stamp=r["request_elapsed_ns"]
                assert type(stamp) is int and stamp>=0
                groups[prefix+key].append(stamp)
            native=exact["layouts"][layout]
            assert native["sanitized"] and native["scenario"]==scenario+"-review"
            result[layout]={"native_status":native["status"],"durable_counts":native["counts"],"stages":{k:metrics(ts) for k,ts in groups.items()}}
    return {"source": source, "original_artifact": receipt["id"], "original_exit": receipt["exit"], "layouts": result,
            "terminal_stage": terminal, "binaries": receipt["binaries"]}

def main():
    baseline_path, binary_path, incoming, output = map(Path, sys.argv[1:])
    baseline = json.loads(baseline_path.read_text())
    binary_baseline = json.loads(binary_path.read_text())["results"]
    sources = {
        "full": "d339c1ba55d5b15e751a91dde57f77f1f04838c2",
        "deferred": "4699f97ef1bdb14740fe0c8e6194580b2f33ff36",
    }
    result = {}
    for scenario, source in sources.items():
        folder = incoming / f"original-{scenario}-review-san-independent-readback"
        item = inspect(folder, scenario, source)
        item["same_stage_time_deltas"] = {}
        for layout, native in item["layouts"].items():
            latest = baseline[scenario]["layouts"][layout]["stages"]
            deltas = {}
            for name, now in native["stages"].items():
                if name not in latest:
                    continue
                old = latest[name]
                # Comparing elapsed time to the last offer at different
                # coverage can reward a truncated run. Always report counts.
                entry = {"previous_count": old["offers"], "current_count": now["offers"]}
                if old["offers"] == now["offers"]:
                    entry["offer_span_delta_ns"] = (now["last_ns"] - now["first_ns"]) - (old["last_ns"] - old["first_ns"])
                if old["median_gap_ns"] is not None and now["median_gap_ns"] is not None:
                    entry["median_gap_delta_ns"] = now["median_gap_ns"] - old["median_gap_ns"]
                deltas[name] = entry
            item["same_stage_time_deltas"][layout] = deltas
        item["binary_comparison"] = {}
        for layout, expected in binary_baseline[scenario]["matrix_executables"].items():
            run_path = layout if layout == "common-6" else f"{scenario}-review/{layout}"
            digest = item["binaries"].get(f"matched/run/{run_path}/r2-offline-conversation")
            item["binary_comparison"][layout] = {
                "previous": expected["latest"], "current": digest,
                "same": digest == expected["latest"] if digest else None,
            }
        optional = folder / "worker-pressure-verification.json"
        if optional.exists():
            item["whole_worker_pressure"] = json.loads(optional.read_text())
        result[scenario] = item
    output.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")

if __name__ == "__main__":
    main()
