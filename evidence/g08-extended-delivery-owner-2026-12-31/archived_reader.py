"""Recheck the producer archive and recompute timing from raw rows."""
from contextlib import ExitStack, closing
import io
import json
from pathlib import Path
import sys
import tarfile
import zipfile

import delivery

from audit_trace import reduction
from r2_cognitive_compatibility_common import projection_ro
from r2_cognitive_layout_fixture import load_manifest, read_group_tx
from r2_cognitive_prepared_cut_verification import E, TABLES, KEYS, validate_image

def verify_pending(work, projection):
    head = projection["head"]
    cut = projection["applied"]
    if head == cut:
        assert projection["current_rows_verified"]
        return []
    assert cut == projection["acknowledged"]
    root = work / "cognitive-prepared"
    manifest = load_manifest(root)
    with ExitStack() as stack:
        source = stack.enter_context(closing(projection_ro(root/"episodic.db")))
        target = stack.enter_context(closing(projection_ro(root/"knowledge.db")))
        source.execute("BEGIN")
        target.execute("BEGIN")
        group = read_group_tx(source, manifest.binding, cut)
        assert group is not None and group.last == head
        suffix = source.execute(
            f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence>? ORDER BY sequence DESC",
            (cut,)).fetchall()
        assert [row[0] for row in suffix] == list(range(head, cut, -1))
        for (table, columns), keys in zip(TABLES.items(), KEYS, strict=True):
            key_ids = tuple(columns.index(k) for k in keys.split(","))
            def row_id(values):
                return tuple(values[i] for i in key_ids)
            query = f"SELECT {','.join(columns)} FROM {table}"
            at_head = {row_id(row): row for row in source.execute(query)}
            for _, entity, _, before, after in suffix:
                if entity != table:
                    continue
                if after is not None:
                    new = validate_image(table, after)
                    assert at_head.pop(row_id(new)) == new
                if before is not None:
                    old = validate_image(table, before)
                    assert row_id(old) not in at_head
                    at_head[row_id(old)] = old
            assert at_head == {row_id(row): row for row in target.execute(query)}, table
        return [{"sequence": seq, "entity": entity, "operation": op, "group_sha256": group.digest.hex()}
                for seq, entity, op, _, _ in reversed(suffix)]

def read_json(zip_file, name):
    return json.loads(zip_file.read(name))

def verify_archive(raw, original, scratch, expected):
    assert delivery.digest(raw) == expected
    incoming = scratch / "original-authentication"
    incoming.mkdir()
    _, file_hashes, native, _, _ = delivery.authenticate(original, scratch / "original-extract", incoming)
    report = {}
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        prior = read_json(archive, "authenticated-input.json")
        assert prior["files"] == file_hashes
        for label in ("control", "profiled"):
            path = label + "/"
            members = set(archive.namelist())
            tar_name = path + "stopped-native.tar.gz"
            if tar_name not in members:
                report[label] = {"stopped_archive_missing": True,
                                 "failure": archive.read(path+"driver-failure.txt").decode()
                                     if path+"driver-failure.txt" in members else None}
                continue
            expected_tar = archive.read(path+"stopped-native.sha256").decode().split()[0]
            tar_bytes = archive.read(tar_name)
            assert delivery.hashlib.sha256(tar_bytes).hexdigest() == expected_tar
            directory = scratch / label
            with tarfile.open(fileobj=io.BytesIO(tar_bytes)) as extracted:
                extracted.extractall(directory, filter="data")
            native_report = delivery.readback(directory/"workspace", native)
            entry = read_json(archive, path+"entry.json")
            assert entry["files"] == file_hashes
            source_log = archive.read(path+"continued.log").decode(errors="replace").splitlines()
            duration = reduction(source_log)
            archived_log = directory/"archived-native.log"
            archived_log.write_bytes(archive.read(path+"continued.log"))
            if path+"timing.json" in members:
                old_timing = read_json(archive, path+"timing.json")
                # Reproduce the producer summary using its original parser,
                # then separately account for rows prefixed by the shell prompt.
                raw_totals, raw_outcomes = delivery.profile(directory/"archived-native.log")
                assert old_timing["scopes"] == raw_totals
                assert old_timing["receipt_semantic_resume_calls"] == raw_outcomes
                assert sum(row["calls"] for row in duration["scopes"].values()) - sum(
                    row["calls"] for row in raw_totals.values()) == duration["shell_prefixed_lines"].get("G08_OWNER", 0)
                assert sum(row[-1] for row in duration["receipt_units"]) - old_timing["extended_units"] == (
                    duration["shell_prefixed_lines"].get("G08_ADMITTED", 0))
            if path+"independent-stopped.json" in members:
                old_stopped = read_json(archive, path+"independent-stopped.json")
                for key in ("state", "position", "sealed", "verification", "observed_sources", "publication"):
                    assert json.loads(json.dumps(native_report["boundary"][key])) == old_stopped["boundary"][key]
            first = {}
            timing = read_json(archive, path+"start.json")
            bounds = []
            total_busy = 0
            for line in archive.read(path+"boundary.jsonl").splitlines():
                data = json.loads(line)
                if "sample_busy_ns" in data:
                    total_busy += 1
                    continue
                assert data["start_ns"] <= data["workspace_read_ns"] <= data["knowledge_read_ns"]
                ns = data["knowledge_read_ns"]-timing["monotonic_ns"]
                if bounds:
                    assert data["position"] >= bounds[-1][1]
                bounds.append((ns, data["position"]))
                if data["sealed"]:
                    first.setdefault("destination_sealed", ns)
                if data["verification"] == [80, 1]:
                    first.setdefault("destination_verified", ns)
                if data["observed_sources"]:
                    first.setdefault("first_native_observation", ns)
                if data["publication"]:
                    first.setdefault("publication", ns)
                if data["state"] == 2:
                    first.setdefault("applied_acknowledgement", ns)
            report[label] = {
                "native": native_report, "timing": duration,
                "pending_projection": verify_pending(directory/"workspace", native_report["projection"]), "first_visible_upper_ns": first,
                "poll_samples": len(bounds), "busy_samples": total_busy,
                "maximum_sample_gap_ns": max((b[0]-a[0] for a, b in zip(bounds, bounds[1:])), default=0),
                "stopped_archive_sha256": expected_tar, "binary_sha256": entry["binary_sha256"],
                "native_stop": read_json(archive, path+"stop.json"),
                "sanitizer_diagnostics": [line for line in source_log if
                    any(term in line for term in ("ERROR: AddressSanitizer", "LeakSanitizer", "runtime error:"))],
            }
    return report

if __name__ == "__main__":
    raw, original, scratch, output = map(Path, sys.argv[1:5])
    delivery.save(output, verify_archive(raw.resolve(), original.resolve(), scratch.resolve(), sys.argv[5]))
