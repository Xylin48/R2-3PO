"""Retain the exact V40 trial inventory and incomplete execution evidence.

The existing detached build/trial functions own all R2 execution. This
module only orchestrates them; it neither retries a failure nor substitutes
synthetic data for a missing result.
"""
import json
import os
import time
import traceback

from r2_cognitive_workload_receipts import comparison_evidence


def trial_plan(repetition: int, observer_mode: str):
    """Alternate order to reduce systematic warmup and host-load bias."""
    assert repetition > 0 and observer_mode in ("poll", "endpoints", "paired")
    modes = ((False, "poll"), (True, "poll"), (True, "endpoints")) if observer_mode == "paired" else (
        (False, "poll"), (True, observer_mode))
    return modes if repetition % 2 else tuple(reversed(modes))


def failure(stage, error):
    return {"stage": stage, "type": type(error).__name__, "message": str(error),
            "traceback": "".join(traceback.format_exception(type(error), error, error.__traceback__))}


def validate_result(result, enabled, observer):
    if (type(result) is not dict or "trial" in result or result.get("enabled") is not enabled or
            result.get("drain_observer") != (observer if enabled else "none") or
            result.get("physical_layout") != ("three-file" if enabled else "disabled")):
        raise ValueError("workload result identity differs from planned trial")
    # Do not mark a result completed if the retained evidence cannot be
    # represented by the same strict JSON contract as the final report.
    json.dumps(result, allow_nan=False)


def execute_workload(root, args, serve, compile_core, run_trial):
    """Stop at the first failed trial; retain every earlier completed result."""
    plan = [{"trial": repetition, "enabled": enabled, "observer": observer,
             "status": "not_started"}
            for repetition in range(1, args.repeat + 1)
            for enabled, observer in trial_plan(repetition, args.drain_observer)]
    results, failures = [], []
    server = thread = None
    previous = os.environ.get("R2_TEST_COGNITIVE")
    try:
        try:
            server, thread = serve()
            url = f"http://127.0.0.1:{server.server_port}"
        except Exception as error:
            failures.append(failure("model-server-start", error))
        else:
            for entry in plan:
                started = time.monotonic()
                repetition, enabled, observer = entry["trial"], entry["enabled"], entry["observer"]
                stage = "trial-directory"
                try:
                    base = root / str(repetition) / (("enabled-" + observer) if enabled else "disabled")
                    base.mkdir(parents=True)
                    os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
                    stage = "compile"
                    binary = compile_core(base, accelerate_reflection=False)
                    stage = "trial"
                    result = run_trial(base, binary, url, enabled, args, observer)
                    stage = "result-validation"
                    validate_result(result, enabled, observer)
                    entry.update(status="completed", result_index=len(results))
                    results.append({"trial": repetition, **result})
                except Exception as error:
                    entry.update(status="failed", failure=failure(stage, error))
                    break
                finally:
                    entry["elapsed_ms"] = (time.monotonic() - started) * 1000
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
    report = {"scope": "partial V40, scripted model, polling latency",
              "configuration": vars(args), "results": results, "comparison": comparison,
              "execution": {"planned": plan, "all_planned_trials_completed": complete,
                            "failures": failures, "incomplete_reasons": reasons}}
    return report, 2 if reasons else 0
