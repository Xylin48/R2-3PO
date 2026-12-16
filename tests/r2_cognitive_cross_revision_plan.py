"""Exact requested trial inventory and receipt checks for cross-revision V40.

Comparison includes the historical baseline and candidate, with common
original installed input. Missing historical instrumentation is explicit.
No acceptance credit or timing claim is derived from the plan alone.
"""
import hashlib
from pathlib import Path

from r2_cognitive_workload_receipts import comparison_evidence, projection_completion
from r2_cognitive_workload_scenarios import scenario_coverage
from r2_cognitive_layout_matrix_summary import get_path, summarize_matrix


def cross_revision_plan(repeat, observer):
    if type(repeat) is not int or repeat <= 0 or observer not in ("poll", "endpoints", "paired"):
        raise ValueError("invalid cross-revision workload plan")
    observers = ("poll", "endpoints") if observer == "paired" else (observer,)
    modes = tuple((source, layout, mode)
                  for source in ("baseline", "candidate")
                  for layout in (("disabled", "three-file") if source == "baseline" else
                                 ("disabled", "three-file", "four-file", "one-file"))
                  for mode in (("poll",) if layout == "disabled" else observers))
    plan = []
    for n in range(1, repeat + 1):
        cycle, shift = divmod(n - 1, len(modes))
        ordered = modes if cycle % 2 == 0 else tuple(reversed(modes))
        for source, layout, mode in ordered[shift:] + ordered[:shift]:
            plan.append({"trial": n, "source": source, "physical_layout": layout,
                         "observer": mode, "enabled": layout != "disabled"})
    return plan


def sha256(value):
    return (type(value) is str and len(value) == 64 and
            all(c in "0123456789abcdef" for c in value))


def retained_cross_binary(root, entry):
    """Check the actual retained executable, not just two agreeing strings."""
    n, source, layout, observer = (entry[k] for k in ("trial", "source", "physical_layout", "observer"))
    if (type(n) is not int or n <= 0 or source not in ("baseline", "candidate") or
            layout not in ("disabled", "three-file", "one-file", "four-file") or
            observer not in ("poll", "endpoints")):
        raise ValueError("invalid cross-revision binary path identity")
    root = Path(root).resolve(strict=True)
    path = root / str(n) / source / (layout + "-" + observer) / "r2-offline-conversation"
    if not path.is_file() or any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError("missing or aliased retained cross-revision binary")
    with path.open("rb") as stream:
        observed = hashlib.file_digest(stream, "sha256").hexdigest()
    if observed != entry.get("binary_sha256"):
        raise ValueError("retained cross-revision binary digest differs")
    return observed


def evaluate_cross_revision(report, expected_config, revisions):
    errors = []
    if report.get("revisions") != revisions:
        return ["cross-revision source identities differ"]
    actual = report.get("configuration")
    if type(actual) is not dict or set(actual) != set(expected_config) or any(
            type(actual[k]) is not type(v) or actual[k] != v for k, v in expected_config.items()):
        return ["requested cross-revision workload configuration differs"]
    expected = cross_revision_plan(expected_config["repeat"], expected_config["drain_observer"])
    planned, results = report.get("planned"), report.get("results")
    if type(planned) is not list or len(planned) != len(expected) or type(results) is not list:
        return ["cross-revision planned inventory differs"]
    if report.get("failures") != []:
        errors.append("one or more original workloads failed")
    common = report.get("common_template")
    if type(common) is not dict or not sha256(common.get("manifest_sha256")):
        return errors + ["common initialized original source seal missing"]
    result_index = 0
    seed = None
    for entry, wanted in zip(planned, expected):
        if type(entry) is not dict or any(type(entry.get(k)) is not type(v) or entry[k] != v
                                          for k, v in wanted.items()):
            return errors + ["cross-revision plan identity differs"]
        if entry.get("status") != "completed":
            errors.append("incomplete trial: " + str(wanted))
            continue
        if (type(entry.get("result_index")) is not int or entry["result_index"] != result_index or
                result_index >= len(results)):
            return errors + ["completed cross-revision result inventory differs"]
        trial = results[result_index]
        result_index += 1
        source, enabled, layout, mode = (wanted[k] for k in ("source", "enabled", "physical_layout", "observer"))
        if (type(trial) is not dict or trial.get("trial") != wanted["trial"] or
                trial.get("source") != source or trial.get("source_revision") != revisions[source] or
                trial.get("physical_layout") != layout or trial.get("enabled") is not enabled or
                trial.get("drain_observer") != (mode if enabled else "none") or
                not sha256(trial.get("binary_sha256")) or entry.get("binary_sha256") != trial["binary_sha256"]):
            return errors + ["completed cross-revision trial or binary identity differs"]
        identity = trial.get("seeded_native_identity")
        if (trial.get("template_manifest_sha256") != common["manifest_sha256"] or
                not sha256(identity) or (seed is not None and identity != seed) or
                trial.get("common_source_preserved") is not True):
            return errors + ["cross-revision initialized source differs"]
        seed = identity
        legacy = source == "baseline"
        if trial.get("telemetry") != ("historical-baseline" if legacy else "candidate"):
            return errors + ["cross-revision telemetry scope differs"]
        if legacy and (trial.get("scheduler") is not None or trial.get("topic_timing") is not None or
                get_path(trial, ("restart", "previous_scheduler")) is not None or
                get_path(trial, ("restart", "foreground", "topic_timing")) is not None):
            return errors + ["historical baseline telemetry was fabricated"]
        if not legacy and (trial.get("topic_timing") is None or
                           (enabled and trial.get("scheduler") is None)):
            errors.append("candidate instrumentation missing")
        if enabled and (trial.get("drained") is not True or trial.get("drained_at_last_live_sample") is not True):
            errors.append("enabled live drain incomplete: " + str(wanted))
        if expected_config["concurrent_writes"] and not get_path(trial, ("native_writer", "transactions_overlapping_foreground")):
            errors.append("native writer did not overlap foreground: " + str(wanted))
        if expected_config["scenario_mix"] and not scenario_coverage(
                trial.get("foreground_requests", []), expected_config["turns"],
                restart=expected_config["restart_foreground"]):
            errors.append("actual context coverage incomplete: " + str(wanted))
        if expected_config["restart_before_drain"] and not isinstance(trial.get("restart"), dict):
            errors.append("requested restart missing: " + str(wanted))
    if result_index != len(results):
        return errors + ["unassigned cross-revision results"]
    if results:
        if not comparison_evidence(results)["matched_corpus_and_foreground_controls"]:
            errors.append("cross-revision corpus or model controls differ")
        if not projection_completion(results)["all_four_file_cuts_current"]:
            errors.append("candidate four-file projection incomplete")
    else:
        errors.append("no completed cross-revision trials")
    return errors


def cross_revision_summary(results, planned):
    """Reuse full per-layout measurements without pooling source revisions."""
    groups = []
    for source in ("baseline", "candidate"):
        local_results, local_plan, global_indices = [], [], []
        for index, entry in enumerate(planned):
            if entry["source"] != source:
                continue
            item = dict(entry)
            if item["status"] == "completed":
                original = results[item["result_index"]]
                if original["source"] != source:
                    raise ValueError("cross-revision summary source differs")
                item["result_index"] = len(local_results)
                local_results.append(original)
            local_plan.append(item)
            global_indices.append(index)
        summary = summarize_matrix(local_results, local_plan)
        for row in summary["groups"]:
            for status in row["statuses"]:
                status["plan_index"] = global_indices[status["plan_index"]]
            groups.append({"source": source, **row})
    return {"scope": "descriptive per-trial measures by source revision; no pooled percentiles, speedup or cold-cache claim",
            "groups": groups}
