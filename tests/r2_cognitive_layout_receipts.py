"""Check matched physical-layout trial receipts independently of the C build.

These checks certify the reported matrix and resource arithmetic, not model
quality, host readiness or the integrity of an untrusted executable.
"""
import hashlib
import math
import statistics

from r2_cognitive_layout_cost import summarize_costs

LAYOUTS = ("one", "three", "four")


def plan(repeat, boundaries, journals):
    # Cycle the order, avoiding a permanently favored first or last layout.
    if (type(repeat) is not int or repeat <= 0 or not boundaries or not journals or
            len(boundaries) != len(set(boundaries)) or len(journals) != len(set(journals)) or
            any(type(b) is not int or b not in (1, 3) for b in boundaries) or
            any(j not in ("DELETE", "WAL") for j in journals)):
        raise ValueError("invalid matched trial configuration")
    jobs = []
    for boundary in boundaries:
        for j, journal in enumerate(journals):
            for repetition in range(1, repeat + 1):
                shift = (repetition - 1 + j + boundary - 1) % len(LAYOUTS)
                for layout in (*LAYOUTS[shift:], *LAYOUTS[:shift]):
                    jobs.append({"boundary": boundary, "journal": journal, "trial": repetition,
                                 "layout": layout, "status": "not_started"})
    return jobs


def number(value):
    if type(value) not in (int, float) or not math.isfinite(value) or value < 0:
        raise ValueError("invalid measured resource value")
    return value


def summarize(trials, expected):
    """Report dispersion only after the exact planned matrix is accepted."""
    if not expected or type(trials) is not list or len(trials) != len(expected):
        raise ValueError("complete accepted trial inventory required for summaries")
    groups = {}
    for entry, planned in zip(trials, expected):
        if (type(entry) is not dict or entry.get("status") != "completed" or
                any(type(entry.get(key)) is not type(planned[key]) or entry[key] != planned[key]
                    for key in ("boundary", "journal", "trial", "layout"))):
            raise ValueError("completed trial does not match planned identity/order")
        key = entry["boundary"], entry["journal"], entry["layout"]
        sample = entry["measurement"]
        if type(sample.get("exit_code")) is not int or sample["exit_code"] != 0:
            raise ValueError("completed trial lacks successful owner exit")
        groups.setdefault(key, []).append({
            "elapsed_seconds": sample["elapsed_seconds"],
            "cpu_seconds": number(sample["cpu_user_seconds"]) + number(sample["cpu_system_seconds"]),
            "max_rss_KiB": sample["max_rss_KiB"],
            "minor_faults": sample["minor_faults"],
            "major_faults": sample["major_faults"],
            "block_input_operations": sample["block_input_operations"],
            "block_output_operations": sample["block_output_operations"],
            "cognitive_apparent_bytes_before": sample["storage_before"]["cognitive_sqlite_bytes"],
            "cognitive_apparent_bytes_after": sample["storage_after"]["cognitive_sqlite_bytes"],
            "cognitive_allocated_bytes_before": sample["storage_before"]["cognitive_sqlite_allocated_bytes"],
            "cognitive_allocated_bytes_after": sample["storage_after"]["cognitive_sqlite_allocated_bytes"],
            "cognitive_sampled_peak_apparent_bytes": sample["sampled_cognitive_file_peaks"]["cognitive_sqlite_bytes"],
            "cognitive_sampled_peak_allocated_bytes": sample["sampled_cognitive_file_peaks"]["cognitive_sqlite_allocated_bytes"],
        })
    result = []
    for (boundary, journal, layout), samples in sorted(groups.items()):
        fields = {}
        for name in samples[0]:
            values = [number(sample[name]) for sample in samples]
            fields[name] = {"min": min(values), "median": statistics.median(values), "max": max(values),
                            "sample_stddev": statistics.stdev(values) if len(values) > 1 else None}
        result.append({"boundary": boundary, "journal": journal, "layout": layout,
                       "trials": len(samples), "resources": fields})
    return result


def hash_string(value):
    return type(value) is str and len(value) == 64 and all(c in "0123456789abcdef" for c in value)


def native_main(receipt, journal):
    if type(receipt) is not dict or receipt.get("journal") != journal:
        raise ValueError("missing native journal receipt")
    main = receipt["main"]
    identity = main["identity"]
    if (type(identity) is not list or len(identity) != 2 or
            any(type(v) is not int or v < 0 for v in identity) or identity[1] == 0 or
            type(main["bytes"]) is not int or main["bytes"] < 100 or not hash_string(main["sha256"])):
        raise ValueError("invalid native file receipt")
    return main


def digest_receipt(value, rows=None):
    return (type(value) is dict and type(value.get("rows")) is int and value["rows"] >= 0 and
            (rows is None or value["rows"] == rows) and hash_string(value.get("sha256")))


def validate_report(report, revision, repeat, boundaries, journals, sanitize, *, require_physical_cost=False):
    """Check the archived child's retained report against the parent's plan.

    The child itself owns initial/final SQLite verification; this check does
    not substitute for those source owners or rerun any measured operation.
    """
    if (type(report) is not dict or report.get("status") != "passed" or "failure" in report or
            report.get("revision") != revision or type(report.get("repeat")) is not int or
            report["repeat"] != repeat or report.get("sanitize") is not sanitize or
            report.get("boundaries", list(boundaries)) != list(boundaries) or
            report.get("journals", list(journals)) != list(journals)):
        raise ValueError("archived workload report did not complete requested configuration")
    expected = plan(repeat, boundaries, journals)
    trials = report["trials"]
    if summarize(trials, expected) != report["resource_summaries"]:
        raise ValueError("retained resource summaries differ from completed trials")
    costs = summarize_costs(trials, report.get("seeds", {}), required=require_physical_cost)
    if costs != report.get("physical_cost_summaries"):
        raise ValueError("retained physical cost summaries differ from completed trials")
    native, semantic, initial = {}, {}, {}
    for entry in trials:
        boundary, journal = entry["boundary"], entry["journal"]
        before = native_main(entry["native_before"], journal)
        after = native_main(entry["native_after"], journal)
        if before != after:
            raise ValueError("native input changed during retained trial")
        identity = (before["bytes"], before["sha256"])
        if native.setdefault((boundary, journal), identity) != identity:
            raise ValueError("retained matched native inputs differ")
        observed = entry["outcome"]
        if (type(observed.get("source_count")) is not int or observed["source_count"] <= 0 or
                type(observed.get("semantic")) is not dict or
                set(observed["semantic"]) != {"decision", "stage", "result", "source_revisions"}):
            raise ValueError("missing matched semantic outcome")
        count, evidence = observed["source_count"], observed["semantic"]
        stage = evidence["stage"]
        if (not digest_receipt(evidence["decision"], 1) or not digest_receipt(evidence["result"], 1) or
                not digest_receipt(evidence["source_revisions"], count) or type(stage) is not list or
                len(stage) != 3 or not digest_receipt(stage[0], 1) or not digest_receipt(stage[1]) or
                stage[1]["rows"] < count or not digest_receipt(stage[2], 1)):
            raise ValueError("invalid matched semantic receipt")
        if semantic.setdefault(boundary, (count, evidence)) != (count, evidence):
            raise ValueError("retained matched operation semantics differ")
        start = entry["initial_outcome"]
        dest = start["destination_stage"]
        if (not digest_receipt(start["decision"], 1) or start["source_stage"] != stage or
                (boundary == 3 and dest != stage) or
                (boundary == 1 and (type(dest) is not list or len(dest) != 3 or
                 any(not digest_receipt(item, 0) for item in dest)))):
            raise ValueError("retained initial transfer boundary differs")
        if initial.setdefault(boundary, start) != start:
            raise ValueError("retained matched initial operations differ")
    return True


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def validate_builds(report, candidate, run, sources):
    """Bind the retained build receipts to actual archive and executable bytes."""
    builds = report["binaries"]
    if type(builds) is not dict or set(builds) != set(sources):
        raise ValueError("retained build inventory differs")
    for name, source in sources.items():
        binary = run / (name + "-owner")
        if builds[name] != {"source_sha256": sha256(candidate / "tests" / source),
                            "binary_sha256": sha256(binary)}:
            raise ValueError("retained build receipt differs: " + name)
    for entry in report["trials"]:
        argv = entry["measurement"]["argv"]
        binary = run / (entry["layout"] + "-owner")
        if type(argv) is not list or not argv or argv[0] != str(binary):
            raise ValueError("measured executable differs from retained build")
