"""V40 descriptive comparison of completed trials, never a topology verdict."""
import math
import statistics


# Do not pool endpoint and polling observers. Do not combine process
# counters across restart: each delta is from its own observed interval.
METRICS = {
    "startup_ms": ("startup_ms",),
    "initial_first_foreground_ms": ("first_foreground_ms",),
    "initial_subsequent_foreground_p50_ms": ("subsequent_foreground_latency", "p50_ms"),
    "initial_subsequent_foreground_p95_ms": ("subsequent_foreground_latency", "p95_ms"),
    "foreground_elapsed_ms": ("foreground_resource_elapsed_ms",),
    "foreground_p50_ms": ("latency", "p50_ms"),
    "foreground_p95_ms": ("latency", "p95_ms"),
    "foreground_max_ms": ("latency", "max_ms"),
    "archive_p95_ms": ("native_timing", "archive", "p95_ms"),
    "retrieval_plan_ms_p95": ("retrieval_timing", "plan_ms", "p95_ms"),
    "restart_retrieval_plan_ms_p95": ("restart", "foreground", "retrieval_timing", "plan_ms", "p95_ms"),
    "retrieval_memory_ms_p95": ("retrieval_timing", "memory_ms", "p95_ms"),
    "restart_retrieval_memory_ms_p95": ("restart", "foreground", "retrieval_timing", "memory_ms", "p95_ms"),
    "retrieval_history_ms_p95": ("retrieval_timing", "history_ms", "p95_ms"),
    "restart_retrieval_history_ms_p95": ("restart", "foreground", "retrieval_timing", "history_ms", "p95_ms"),
    "retrieval_assembly_ms_p95": ("retrieval_timing", "assembly_ms", "p95_ms"),
    "restart_retrieval_assembly_ms_p95": ("restart", "foreground", "retrieval_timing", "assembly_ms", "p95_ms"),
    "native_selection_p95_ms": ("topic_timing", "native_selection", "p95_ms"),
    "relation_lookup_p95_ms": ("topic_timing", "relation_lookup", "p95_ms"),
    "rendered_relations": ("topic_timing", "rendered_relations"),
    "native_rows_total": ("topic_timing", "native_rows_total"),
    "verified_cues_total": ("topic_timing", "verified_cues_total"),
    "relation_rendered_turn_fraction": ("topic_timing", "relation_rendered_turn_fraction"),
    "relation_lookup_attempts": ("topic_timing", "relation_lookup_attempts"),
    "relation_lookup_hits": ("topic_timing", "relation_lookup_hits"),
    "relation_lookup_errors": ("topic_timing", "relation_lookup_errors"),
    "relation_lookup_hit_fraction": ("topic_timing", "relation_lookup_hit_fraction"),
    "relation_source_checks": ("topic_timing", "relation_source_checks"),
    "relation_verified_source_checks": ("topic_timing", "relation_verified_source_checks"),
    "relation_verified_source_fraction": ("topic_timing", "relation_verified_source_fraction"),
    "input_bytes_median": ("input_bytes", "median"),
    "foreground_cpu_seconds": ("foreground_resource_delta", "counter_delta", "cpu_seconds"),
    "foreground_read_bytes": ("foreground_resource_delta", "counter_delta", "io_read_bytes"),
    "foreground_write_bytes": ("foreground_resource_delta", "counter_delta", "io_write_bytes"),
    "foreground_rss_high_water_KiB": ("foreground_resources", "VmHWM_KiB"),
    "foreground_wal_bytes_at_end": ("foreground_resources", "sqlite_wal_bytes"),
    "closed_cognitive_allocated_bytes": ("closed_storage", "cognitive_sqlite_allocated_bytes"),
    "closed_native_allocated_bytes": ("closed_storage", "native_sqlite_allocated_bytes"),
    "shutdown_ms": ("shutdown_ms",),
    "restart_startup_ms": ("restart", "startup_ms"),
    "restart_previous_shutdown_ms": ("restart", "previous_shutdown_ms"),
    "restart_first_reply_ms": ("restart", "foreground", "first_reply_ms"),
    "restart_subsequent_p50_ms": ("restart", "foreground", "subsequent_latency", "p50_ms"),
    "restart_subsequent_p95_ms": ("restart", "foreground", "subsequent_latency", "p95_ms"),
    "restart_foreground_resource_elapsed_ms": ("restart", "foreground", "resource_elapsed_ms"),
    "drain_last_sample_ms": ("live_drain", "last_sample_ms"),
    "drain_observer_total_ms": ("live_drain", "observer_total_ms"),
    "drain_cpu_seconds": ("live_drain", "resource_delta", "counter_delta", "cpu_seconds"),
    "drain_peak_rss_KiB": ("live_drain", "resource_peaks", "VmRSS_KiB"),
    "drain_peak_wal_bytes": ("live_drain", "resource_peaks", "sqlite_wal_bytes"),
    "disabled_idle_cpu_seconds": ("disabled_idle_window", "counter_delta", "cpu_seconds"),
    "appended_ack_visibility_age_upper_ms": ("delivery_timeline", "summary", "max_ack_visibility_age_upper_ms"),
    "appended_pending_observation_age_lower_ms": ("delivery_timeline", "summary", "max_pending_observation_age_lower_ms"),
    "historical_pending_age_since_start_ms": ("delivery_timeline", "summary", "historical_pending_age_since_start_ms"),
    "appended_last_unavailable": ("delivery_timeline", "summary", "unavailable_last"),
    "appended_last_sampled_pending": ("delivery_timeline", "summary", "sampled_pending_last"),
    **{"reasoning_offer_"+key: ("model_observation","reasoning_offers","summary",key) for key in (
        "requests","decoded","unavailable","extended_offers","inventory_offers","comparison_pending_offers",
        "inventory_incomplete_offers","native_sweep_not_validated_offers","max_included_slots",
        "max_synthesis_page_rows","max_unvisited_roots","max_unassessed_roots","max_deferred_roots",
        "max_unresolved_roots")},
    **{"semantic_"+key: ("semantic_backlog", "final", key) for key in (
        "candidates", "classification_rows", "cue_rows", "reconciliation_pending_materialized_events",
        "reconciliation_unknown_candidates", "bootstrap_missing_events", "catalogs_with_matching_completed_boundary",
        "stored_catalog_dependencies", "stored_catalog_roots", "stored_native_unvisited", "stored_native_unchecked",
        "active_checkpoint_passes", "active_passes_without_total", "stored_semantic_unvisited",
        "stored_semantic_unassessed", "stored_semantic_deferred", "stored_semantic_gaps")},
    **{"semantic_epoch_"+key: ("semantic_backlog", "epoch_total", key) for key in (
        "global_serial_delta", "shared_barrier_delta", "history_stamp_changed_candidates",
        "inventory_stamp_changed_candidates", "membership_stamp_changed_candidates",
        "effective_epoch_changed_candidates", "effective_membership_epoch_changed_candidates")},
}

# A restart resets the worker's counters. Keep each process interval
# separate; without restart the final interval includes foreground and drain.
for key in ("units", "slices", "fast_slices", "foreground_skips", "work_ms",
            "optional", "blocked", "yielded", "recent", "recent_offers",
            "model_attempts"):
    METRICS["final_process_scheduler_" + key] = ("scheduler", key)
    METRICS["pre_restart_scheduler_" + key] = ("restart", "previous_scheduler", key)



# Model requests are actual fixture traffic, not estimates of inference calls
# completed or token counts. Keep distinct process intervals.
for phase in ("initial_process", "restart_process"):
    for key in ("requests", "responses_observed", "responses_not_observed",
                "request_text_bytes", "observed_response_text_bytes"):
        METRICS[phase + "_model_" + key] = ("model_observation", "phases", phase, key)
    for key in ("foreground_answer", "retrieval_planner", "formation", "concept_reasoning", "other"):
        METRICS[phase + "_model_" + key] = ("model_observation", "phases", phase, "by_stage", key)


for phase, prefix in (("final", ("sqlite_profiles",)), ("pre_restart", ("restart", "previous_sqlite_profiles"))):
    for role in ("native-memory", "native-memory-retrieval", "foreground-index", "foreground-queue",
                 "derived-workspace", "derived-queue", "derived-index", "derived-single",
                 "derived-episodic", "derived-knowledge"):
        for key in ("statements", "readonly", "elapsed_ns", "vm_steps", "fullscan_steps"):
            METRICS[f"{phase}_{role}_{key}"] = (*prefix, role, "profile_totals", key)
        for key in ("readonly_result_rows", "page_cache_hit_fraction", "max_connection_end_cache_bytes"):
            METRICS[f"{phase}_{role}_{key}"] = (*prefix, role, key)
        for key in ("transaction_spans", "transaction_partial_ends", "transaction_total_ns",
                    "transaction_max_ns", "transaction_begin_statement_ns",
                    "connections_open_at_start", "connections_open_at_end"):
            METRICS[f"{phase}_{role}_{key}"] = (*prefix, role, "explicit_transactions", key)


from r2_cognitive_sqlite_contention import ROLES as CONTENTION_ROLES

for phase, prefix in (("final", ("sqlite_contention",)),
                      ("pre_restart", ("restart", "previous_sqlite_contention"))):
    for role in CONTENTION_ROLES:
        for key in ("calls", "busy", "locked", "invalid"):
            METRICS[f"{phase}_{role}_sqlite_{key}"] = (*prefix, "roles", role, key)
        for key in ("sleeps", "sleep_us", "sleep_ns"):
            METRICS[f"{phase}_{role}_sqlite_{key}"] = (*prefix, "retry_sleep", role, key)


def get_path(value, path):
    for key in path:
        if not isinstance(value, dict):
            return None
        value = value.get(key)
    return value


def describe(values):
    """Missing observations remain missing, including unavailable I/O."""
    seen = []
    for value in values:
        if value is None:
            continue
        if type(value) not in (int, float) or not math.isfinite(value) or value < 0:
            raise ValueError("invalid workload measurement")
        seen.append(value)
    result = {"trials": len(values), "observed": len(seen), "missing": len(values) - len(seen)}
    result.update({key: None for key in ("min", "median", "max", "sample_stdev")})
    if seen:
        result.update(min=min(seen), median=statistics.median(seen), max=max(seen),
                      sample_stdev=statistics.stdev(seen) if len(seen) > 1 else None)
    return result


def writer_wait(trial):
    windows = get_path(trial, ("native_writer", "windows"))
    if not windows:
        return None
    return max(window["offer_to_acquire_ms"] for window in windows)


def summarize_matrix(results, plan):
    """Keep failure inventory and per-cohort progress separate from timings.

    Completed trials are descriptive even if overall acceptance failed.
    Never infer a speedup, continuous fairness, model quality, or cold
    cache behavior from these sampled scripted-model results.
    """
    groups = {}
    for index, entry in enumerate(plan):
        key = (entry["physical_layout"], entry["observer"])
        group = groups.setdefault(key, {"entries": [], "results": []})
        group["entries"].append((index, entry))
        if entry["status"] == "completed":
            ri = entry["result_index"]
            trial = results[ri]
            if (trial["trial"] != entry["trial"] or trial["physical_layout"] != key[0]
                    or trial["enabled"] is not entry["enabled"]
                    or trial["drain_observer"] != (key[1] if entry["enabled"] else "none")):
                raise ValueError("comparison summary trial identity mismatch")
            group["results"].append(trial)
    output = []
    for (layout, observer), group in sorted(groups.items()):
        trials = group["results"]
        entries = group["entries"]
        metrics = {name: describe([get_path(t, path) for t in trials]) for name, path in METRICS.items()}
        metrics["writer_max_offer_to_acquire_ms"] = describe([writer_wait(t) for t in trials])
        cohorts = {}
        names = {name for trial in trials for name in (get_path(trial, ("live_drain", "cohorts")) or {})}
        for name in sorted(names):
            prefix = ("live_drain", "cohorts", name)
            cohorts[name] = {field: describe([get_path(t, prefix + (field,)) for t in trials])
                             for field in ("initial_remaining", "last_remaining",
                                           "first_progress_ms", "first_complete_ms",
                                           "longest_sampled_pending_without_increase_ms",
                                           "ack_regression_samples")}
        output.append({"physical_layout": layout, "observer": observer,
                       "planned": len(entries), "completed": len(trials),
                       "statuses": [{"plan_index": i, "repetition": e["trial"],
                                     "status": e["status"], "stage": e.get("stage")}
                                    for i, e in entries],
                       "metrics": metrics, "drain_cohorts": cohorts})
    return {"scope": "per-trial descriptive ranges, medians and sample deviations; no pooled percentiles or continuous fairness proof",
            "groups": output}
