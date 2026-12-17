"""Retain the exact V40 trial inventory and incomplete execution evidence.

The existing detached build/trial functions own all R2 execution. This
module only orchestrates them; it neither retries a failure nor substitutes
synthetic data for a missing result.
"""
import json
import os
from pathlib import Path
import tempfile
import time
import traceback

from r2_cognitive_workload_receipts import comparison_evidence, projection_completion
from r2_cognitive_delivery_timeline import valid_delivery_timeline
from r2_cognitive_semantic_backlog import valid_report as valid_semantic_backlog
from r2_cognitive_reasoning_observation import valid_reasoning_observation
from r2_cognitive_model_observation import verify_model_transcript
from r2_cognitive_workload_scenarios import scenario_coverage


def trial_plan(repetition: int, observer_mode: str):
    """Rotate each mode through every position before reversing the cycle."""
    if type(repetition) is not int or repetition <= 0 or observer_mode not in ("poll", "endpoints", "paired"):
        raise ValueError("invalid workload repetition or observer mode")
    modes = ((False, "poll"), (True, "poll"), (True, "endpoints")) if observer_mode == "paired" else (
        (False, "poll"), (True, observer_mode))
    cycle, shift = divmod(repetition - 1, len(modes))
    if cycle % 2:
        modes = tuple(reversed(modes))
    return modes[shift:] + modes[:shift]


def layout_trial_plan(repetition: int, observer_mode: str):
    """Same rotation, but never collapse the three enabled placements."""
    if type(repetition) is not int or repetition <= 0 or observer_mode not in ("poll", "endpoints", "paired"):
        raise ValueError("invalid layout workload repetition or observer mode")
    observers = ("poll", "endpoints") if observer_mode == "paired" else (observer_mode,)
    modes = (("disabled", "poll"),) + tuple(
        (layout, observer) for layout in ("three-file", "four-file", "one-file")
        for observer in observers)
    cycle, shift = divmod(repetition - 1, len(modes))
    if cycle % 2:
        modes = tuple(reversed(modes))
    return modes[shift:] + modes[:shift]


def failure(stage, error):
    return {"stage": stage, "type": type(error).__name__, "message": str(error),
            "traceback": "".join(traceback.format_exception(type(error), error, error.__traceback__))}


def validate_result(result, enabled, observer, layout=None, template=None, *, artifact_root=None):
    expected_layout = layout or ("three-file" if enabled else "disabled")
    if (type(result) is not dict or "trial" in result or result.get("enabled") is not enabled or
            result.get("drain_observer") != (observer if enabled else "none") or
            result.get("physical_layout") != expected_layout):
        raise ValueError("workload result identity differs from planned trial")
    if template is not None and result.get("template_manifest_sha256") != template["receipt"]["manifest_sha256"]:
        raise ValueError("workload trial did not retain common template identity")
    if template is not None and enabled and not valid_delivery_timeline(
            result.get("delivery_timeline"), result.get("native_writer"), result.get("live_drain")):
        raise ValueError("matched workload delivery timeline incomplete or inconsistent")
    if not enabled and result.get("delivery_timeline") is not None:
        raise ValueError("disabled workload reported cognitive delivery evidence")
    if template is not None and not valid_reasoning_observation(
            result.get("model_observation"), strict=True, enabled=enabled):
        raise ValueError("matched workload reasoning offer evidence incomplete or inconsistent")
    if template is not None and enabled and not valid_semantic_backlog(
            result.get("semantic_backlog"), expected_layout, result.get("restart") is not None):
        raise ValueError("matched workload semantic backlog evidence incomplete or inconsistent")
    if not enabled and result.get("semantic_backlog") is not None:
        raise ValueError("disabled workload reported semantic backlog evidence")
    if artifact_root is not None and (template is not None or result.get("model_observation") is not None):
        verify_model_transcript(artifact_root, result.get("model_observation"),
                                strict=template is not None, enabled=enabled)
    # Do not mark a result completed if the retained evidence cannot be
    # represented by the same strict JSON contract as the final report.
    json.dumps(result, allow_nan=False)


def retain_report(root, report):
    """Publish a complete progress image, never overwrite it with partial JSON."""
    target = root / "workload-progress.json"
    fd, name = tempfile.mkstemp(prefix=".workload-progress-", dir=root)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(name, target)
    finally:
        if os.path.exists(name):
            os.unlink(name)


def execute_workload(root, args, serve, compile_core, run_trial, *, retain=False, prepare_template=None):
    """Stop at the first failed trial; retain every earlier completed result."""
    if not __debug__:
        raise RuntimeError("mixed workload acceptance requires Python assertions")
    if type(args.repeat) is not int or args.repeat <= 0:
        raise ValueError("positive trial repetition count required")
    root = Path(root).absolute()
    if retain and (not root.is_dir() or any(p.is_symlink() for p in (root, *root.parents))
                   or any(root.iterdir())):
        raise ValueError("retained workload requires an empty regular directory")
    matrix = getattr(args, "layout_matrix", False)
    if matrix and prepare_template is None:
        raise ValueError("layout matrix requires an initialized native template")
    if matrix:
        plan = [{"trial": repetition, "enabled": layout != "disabled", "observer": observer,
                 "physical_layout": layout, "status": "not_started"}
                for repetition in range(1, args.repeat + 1)
                for layout, observer in layout_trial_plan(repetition, args.drain_observer)]
    else:
        plan = [{"trial": repetition, "enabled": enabled, "observer": observer,
                 "status": "not_started"}
                for repetition in range(1, args.repeat + 1)
                for enabled, observer in trial_plan(repetition, args.drain_observer)]
    results, failures = [], []
    comparison = None
    report = {"scope": "partial V40, scripted model, polling latency",
              "configuration": vars(args).copy(), "results": results, "comparison": None,
              "status": "running",
              "execution": {"planned": plan, "all_planned_trials_completed": False,
                            "failures": failures, "incomplete_reasons": ["execution in progress"]}}

    if matrix:
        report["scope"] = "partial V40, common initialized original host, scripted model, all physical placements"
        report["common_template"] = None

    def persist():
        if retain:
            retain_report(root, report)

    persist()
    server = thread = None
    previous = os.environ.get("R2_TEST_COGNITIVE")
    try:
        try:
            server, thread = serve()
            url = f"http://127.0.0.1:{server.server_port}"
        except Exception as error:
            failures.append(failure("model-server-start", error))
        else:
            template = None
            if matrix:
                try:
                    template = prepare_template(root, url, args)
                    report["common_template"] = template["receipt"]
                except Exception as error:
                    failures.append(failure("common-template", error))
                persist()
            for entry in plan if not failures else ():
                started = time.monotonic()
                repetition, enabled, observer = entry["trial"], entry["enabled"], entry["observer"]
                stage = "trial-directory"
                entry.update(status="started", stage=stage)
                persist()
                try:
                    layout = entry.get("physical_layout")
                    name = (layout + "-" + observer if enabled else "disabled") if matrix else (
                        ("enabled-" + observer) if enabled else "disabled")
                    base = root / str(repetition) / name
                    base.mkdir(parents=True)
                    os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
                    stage = "compile"
                    entry["stage"] = stage
                    persist()
                    instrumentation = {"sqlite_contention": True} if getattr(args, "sqlite_profile", False) else {}
                    if matrix:
                        binary = compile_core(base, accelerate_reflection=False,
                                              prepared_layout=layout == "four-file", single_layout=layout == "one-file",
                                              **instrumentation)
                    else:
                        binary = compile_core(base, accelerate_reflection=False, **instrumentation)
                    stage = "trial"
                    entry["stage"] = stage
                    persist()
                    result = (run_trial(base, binary, url, enabled, args, observer,
                                        layout=layout, template=template) if matrix else
                              run_trial(base, binary, url, enabled, args, observer))
                    stage = "result-validation"
                    entry["stage"] = stage
                    persist()
                    validate_result(result, enabled, observer, layout, template, artifact_root=base)
                    entry.update(status="completed", stage="completed", result_index=len(results))
                    results.append({"trial": repetition, **result})
                except Exception as error:
                    entry.update(status="failed", failure=failure(stage, error))
                    break
                except BaseException as error:
                    entry.update(status="interrupted", failure=failure(stage, error))
                    raise
                finally:
                    entry["elapsed_ms"] = (time.monotonic() - started) * 1000
                    persist()
    except BaseException as error:
        report["status"] = "interrupted"
        report["execution"]["incomplete_reasons"] = ["execution interrupted"]
        failures.append(failure("execution-interrupted", error))
        raise
    finally:
        # Preserve the original fixture environment even if a build, trial,
        # or model-server cleanup failed. No failed trial is rerun here.
        if previous is None:
            os.environ.pop("R2_TEST_COGNITIVE", None)
        else:
            os.environ["R2_TEST_COGNITIVE"] = previous
        if server is not None:
            for stage, close in (("model-server-shutdown", server.shutdown),
                                 ("model-server-close", server.server_close)):
                try:
                    close()
                except Exception as error:
                    failures.append(failure(stage, error))
        if thread is not None:
            try:
                thread.join(timeout=3)
                if thread.is_alive():
                    raise RuntimeError("model fixture thread did not terminate")
            except Exception as error:
                failures.append(failure("model-server-join", error))
        persist()

    complete = bool(plan) and all(entry["status"] == "completed" for entry in plan)
    comparison = None
    reasons = []
    if not complete:
        reasons.append("planned trial inventory incomplete")
    if failures:
        reasons.append("workload infrastructure failure")
    if complete:
        try:
            comparison = comparison_evidence(results)
            if not comparison["matched_corpus_and_foreground_controls"]:
                reasons.append("corpus or foreground controls differ")
            if matrix:
                seed = results[0].get("seeded_native_identity")
                comparison["matched_initialized_seed"] = (type(seed) is str and bool(seed) and
                    all(result.get("seeded_native_identity") == seed and
                        result.get("template_manifest_sha256") == report["common_template"]["manifest_sha256"]
                        for result in results))
                if not comparison["matched_initialized_seed"]:
                    reasons.append("initialized native seed differs across placements")
                comparison["closed_projection"] = projection_completion(results)
                if not comparison["closed_projection"]["all_four_file_cuts_current"]:
                    reasons.append("four-file projection incomplete at closed observation")
                if args.concurrent_writes:
                    # Report evidence separately from workload completion:
                    # sparse endpoint sampling can miss a valid admission.
                    comparison["recent_priority_by_layout"] = {
                        layout: {
                            "observed_trials": sum(
                                trial.get("recent_priority", {}).get("status") == "observed"
                                for trial in results if trial["physical_layout"] == layout),
                            "completed_trials": sum(trial["physical_layout"] == layout
                                                    for trial in results)}
                        for layout in ("three-file", "four-file", "one-file")
                    }
                    comparison["recent_priority_observed_all_layouts"] = all(
                        row["observed_trials"] > 0
                        for row in comparison["recent_priority_by_layout"].values())
            if getattr(args, "scenario_mix", False):
                comparison["scenario_context_coverage"] = all(
                    scenario_coverage(result["foreground_requests"], args.turns,
                                      restart=getattr(args, "restart_foreground", False)) for result in results)
                if not comparison["scenario_context_coverage"]:
                    reasons.append("one or more scripted scenario contexts incomplete")
            if args.concurrent_writes and any(not result["native_writer"]["transactions_overlapping_foreground"]
                                              for result in results):
                reasons.append("concurrent writer did not overlap foreground")
            # Completion observed only after shutdown is not live acceptance.
            if any(not (result["drained"] and result["drained_at_last_live_sample"])
                   for result in results if result["enabled"]):
                reasons.append("enabled live drain incomplete")
        except Exception as error:
            failures.append(failure("comparison", error))
            reasons.append("comparison evidence invalid")
    if matrix:
        from r2_cognitive_layout_matrix_summary import summarize_matrix
        try:
            report["layout_summary"] = summarize_matrix(results, plan)
        except Exception as error:
            failures.append(failure("layout-summary", error))
            reasons.append("layout measurement summary invalid")
    report.update(status="failed" if reasons else "passed", comparison=comparison)
    report["execution"].update(all_planned_trials_completed=complete, incomplete_reasons=reasons)
    persist()
    return report, 2 if reasons else 0
