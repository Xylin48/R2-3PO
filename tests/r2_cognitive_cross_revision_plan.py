"""Exact requested trial inventory and receipt checks for cross-revision V40.

Comparison includes the historical baseline and candidate, with common
original installed input. Missing historical instrumentation is explicit.
No acceptance credit or timing claim is derived from the plan alone.
"""
import hashlib
from pathlib import Path

from r2_cognitive_scheduler_lane_observation import valid_lane_observation, valid_aux_observation
from r2_cognitive_workload_receipts import comparison_evidence, projection_completion
from r2_cognitive_delivery_timeline import valid_delivery_timeline
from r2_cognitive_semantic_backlog import valid_report as valid_semantic_backlog
from r2_cognitive_reasoning_observation import valid_reasoning_observation
from r2_cognitive_workload_scenarios import scenario_coverage
from r2_cognitive_layout_matrix_summary import get_path, summarize_matrix


def cross_revision_plan(repeat, observer, cache_protocol="uncontrolled"):
    if type(repeat) is not int or repeat <= 0 or observer not in ("poll", "endpoints", "paired"):
        raise ValueError("invalid cross-revision workload plan")
    if cache_protocol not in ("uncontrolled", "cold", "warm", "paired"):
        raise ValueError("invalid cache protocol")
    cache_states = ("cold", "warm") if cache_protocol == "paired" else (cache_protocol,)
    observers = ("poll", "endpoints") if observer == "paired" else (observer,)
    modes = tuple((source, layout, mode, cache_state)
                  for source in ("baseline", "candidate")
                  for layout in (("disabled", "three-file") if source == "baseline" else
                                 ("disabled", "three-file", "four-file", "one-file"))
                  for mode in (("poll",) if layout == "disabled" else observers)
                  for cache_state in cache_states)
    plan = []
    for n in range(1, repeat + 1):
        cycle, shift = divmod(n - 1, len(modes))
        ordered = modes if cycle % 2 == 0 else tuple(reversed(modes))
        for source, layout, mode, cache_state in ordered[shift:] + ordered[:shift]:
            entry = {"trial": n, "source": source, "physical_layout": layout,
                     "observer": mode, "enabled": layout != "disabled"}
            if cache_state != "uncontrolled":
                entry["cache_state"] = cache_state
            plan.append(entry)
    return plan


def sha256(value):
    return (type(value) is str and len(value) == 64 and
            all(c in "0123456789abcdef" for c in value))


def cross_trial_directory(root, entry):
    n, source, layout, observer = (entry[k] for k in ("trial", "source", "physical_layout", "observer"))
    if (type(n) is not int or n <= 0 or source not in ("baseline", "candidate") or
            layout not in ("disabled", "three-file", "one-file", "four-file") or
            observer not in ("poll", "endpoints")):
        raise ValueError("invalid cross-revision binary path identity")
    cache_state = entry.get("cache_state")
    if cache_state not in (None, "cold", "warm"):
        raise ValueError("invalid cross-revision cache path identity")
    suffix = "-" + cache_state if cache_state is not None else ""
    return Path(root) / str(n) / source / (layout + "-" + observer + suffix)


def retained_cross_binary(root, entry):
    """Check the actual retained executable, not just two agreeing strings."""
    root = Path(root).resolve(strict=True)
    path = cross_trial_directory(root, entry) / "r2-offline-conversation"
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
    expected = cross_revision_plan(expected_config["repeat"], expected_config["drain_observer"],
                                   expected_config.get("cache_protocol", "uncontrolled"))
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
    query_event = None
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
        cache_state = wanted.get("cache_state")
        if entry.get("cache_state") != cache_state or trial.get("cache_state") != cache_state:
            return errors + ["completed trial cache identity differs"]
        if cache_state is not None:
            from r2_cognitive_cache_protocol import established_cache
            from r2_cognitive_query_plan_workload import query_plan_errors
            if (not established_cache(trial.get("cache_start"), cache_state) or
                    trial["cache_start"]["storage_scope_sha256"] != get_path(trial, ("initial_storage", "storage_scope_sha256"))):
                errors.append("initial database cache not established: " + str(wanted))
            if expected_config["restart_before_drain"] and (not established_cache(
                    get_path(trial, ("restart", "cache_start")), cache_state) or
                    get_path(trial, ("restart", "cache_start", "storage_scope_sha256")) !=
                    get_path(trial, ("restart", "previous_closed_storage", "storage_scope_sha256"))):
                errors.append("restart database cache not established: " + str(wanted))
            event = trial.get("query_native_event")
            if query_event is None:
                query_event = event
            elif query_event != event:
                errors.append("selected native query event differs across trials")
            errors.extend(query_plan_errors(trial.get("query_plans"), layout, event))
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
        # Candidate lane counts must reconcile to the actual per-process
        # scheduler units; historical and disabled trials cannot invent data.
        current_lanes = trial.get("scheduler_lanes")
        previous_lanes = get_path(trial, ("restart", "previous_scheduler_lanes"))
        current_aux = trial.get("scheduler_aux")
        previous_aux = get_path(trial, ("restart", "previous_scheduler_aux"))
        if legacy or not enabled:
            if any(record is not None for record in (current_lanes, previous_lanes, current_aux, previous_aux)):
                errors.append("uninstrumented scheduler lane telemetry fabricated")
        else:
            if not valid_lane_observation(current_lanes, layout, get_path(trial, ("scheduler", "units"))):
                errors.append("candidate scheduler lane evidence incomplete")
            if not valid_aux_observation(current_aux, layout, trial.get("scheduler")):
                errors.append("candidate optional/probe evidence incomplete")
            if expected_config["restart_before_drain"]:
                if not valid_lane_observation(previous_lanes, layout,
                        get_path(trial, ("restart", "previous_scheduler", "units"))):
                    errors.append("candidate pre-restart scheduler lane evidence incomplete")
                if not valid_aux_observation(previous_aux, layout, get_path(trial, ("restart", "previous_scheduler"))):
                    errors.append("candidate pre-restart optional/probe evidence incomplete")
            elif previous_lanes is not None or previous_aux is not None:
                errors.append("unexpected pre-restart scheduler lane evidence")
        if not valid_reasoning_observation(trial.get("model_observation"), strict=not legacy, enabled=enabled):
            errors.append("actual reasoning offer measurement missing or inconsistent")
        if enabled and not legacy:
            if not valid_semantic_backlog(trial.get("semantic_backlog"), layout, expected_config["restart_before_drain"]):
                errors.append("stopped semantic backlog evidence incomplete")
        elif trial.get("semantic_backlog") is not None:
            errors.append("uninstrumented semantic backlog evidence fabricated")
        if enabled and not valid_delivery_timeline(trial.get("delivery_timeline"), trial.get("native_writer"),
                                                  trial.get("live_drain")):
            errors.append("live native delivery age evidence incomplete: " + str(wanted))
        if not enabled and trial.get("delivery_timeline") is not None:
            errors.append("disabled native delivery age evidence fabricated")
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
    modes = {(entry["source"], entry.get("cache_state")) for entry in planned}
    for source, cache_state in sorted(modes, key=lambda mode: (mode[0], mode[1] or "")):
        local_results, local_plan, global_indices = [], [], []
        for index, entry in enumerate(planned):
            if entry["source"] != source or entry.get("cache_state") != cache_state:
                continue
            item = dict(entry)
            if item["status"] == "completed":
                original = results[item["result_index"]]
                if original["source"] != source or original.get("cache_state") != cache_state:
                    raise ValueError("cross-revision summary source/cache differs")
                item["result_index"] = len(local_results)
                local_results.append(original)
            local_plan.append(item)
            global_indices.append(index)
        summary = summarize_matrix(local_results, local_plan)
        for row in summary["groups"]:
            for status in row["statuses"]:
                status["plan_index"] = global_indices[status["plan_index"]]
            groups.append({"source": source, **({"cache_state": cache_state} if cache_state is not None else {}), **row})
    return {"scope": "descriptive per-trial measures by source revision and observed/requested database cache state; no pooled percentiles or speedup",
            "groups": groups}
