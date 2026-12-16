"""Measure one actual detached owner process, excluding assembly and readback.

Linux wait4 supplies per-child resource totals even for short-lived workers.
File samples are observations, not exact high-water values or disk I/O.
No database is opened by the measurement loop.
"""
from pathlib import Path
import os
import signal
import subprocess
import threading
import time

from r2_cognitive_resource_observation import storage_snapshot


def measured(argv, root, paths, timeout=900, interval=.05, *, log=None):
    if timeout <= 0 or interval <= 0:
        raise ValueError("positive measurement timeout and interval required")
    root = Path(root).absolute()
    # The original one-operation API keeps its existing output names.
    # A multi-operation fixture uses exclusive, case-local phase logs.
    log = root / "operation" if log is None else Path(log).absolute()
    if (not log.is_relative_to(root) or log == root or log.suffix or not log.parent.is_dir() or
            any(part.is_symlink() for part in (log, *log.parents))):
        raise ValueError("measurement log must be a case-local extensionless path")
    before = storage_snapshot(root, cognitive_paths=paths)
    peaks = {key: value for key, value in before.items()
             if key.startswith("cognitive_") and key.endswith("_bytes")}
    samples = 0

    def sample():
        nonlocal samples
        observed = storage_snapshot(root, cognitive_paths=paths)
        if observed["storage_scope_sha256"] != before["storage_scope_sha256"]:
            raise ValueError("measurement directory identity changed")
        for key in peaks:
            peaks[key] = max(peaks[key], observed[key])
        samples += 1
        return observed

    with log.with_suffix(".stdout").open("xb") as output, log.with_suffix(".stderr").open("xb") as errors:
        start = time.monotonic()
        child = subprocess.Popen(argv, cwd=root, stdout=output, stderr=errors,
                                 start_new_session=True)
        # A blocking per-PID reaper timestamps exit independently of the
        # sampling interval. Polling wait4 would quantize short trials by
        # up to one entire interval and bias a fast layout comparison.
        finished = threading.Event()
        result = {}

        def reap():
            try:
                _, status, usage = os.wait4(child.pid, 0)
                result.update(status=status, usage=usage, elapsed=time.monotonic() - start)
            except BaseException as error:
                result["error"] = error
            finally:
                finished.set()

        waiter = threading.Thread(target=reap)
        started = False
        try:
            waiter.start()
            started = True
            while not finished.is_set():
                remaining = timeout - (time.monotonic() - start)
                if remaining <= 0:
                    raise subprocess.TimeoutExpired(argv, timeout)
                sample()
                finished.wait(min(interval, max(0, timeout - (time.monotonic() - start))))
            waiter.join()
            if "error" in result:
                raise result["error"]
            child.returncode = os.waitstatus_to_exitcode(result["status"])
            elapsed, usage = result["elapsed"], result["usage"]
            # A slow storage sample may span the deadline and the child exit.
            # Compare the reaper timestamp, not when the sampler returned.
            if elapsed > timeout:
                raise subprocess.TimeoutExpired(argv, timeout)
        except BaseException:
            if not finished.is_set():
                try:
                    os.killpg(child.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
            if started:
                waiter.join()
                if "status" in result:
                    child.returncode = os.waitstatus_to_exitcode(result["status"])
            else:
                _, status, _ = os.wait4(child.pid, 0)
                child.returncode = os.waitstatus_to_exitcode(status)
            raise
    after = sample()
    return {
        "argv": list(map(str, argv)), "exit_code": child.returncode,
        "elapsed_seconds": elapsed,
        "cpu_user_seconds": usage.ru_utime, "cpu_system_seconds": usage.ru_stime,
        "max_rss_KiB": usage.ru_maxrss, "minor_faults": usage.ru_minflt,
        "major_faults": usage.ru_majflt,
        "block_input_operations": usage.ru_inblock,
        "block_output_operations": usage.ru_oublock,
        "voluntary_context_switches": usage.ru_nvcsw,
        "involuntary_context_switches": usage.ru_nivcsw,
        "storage_before": before, "storage_after": after,
        "sampled_cognitive_file_peaks": peaks,
        "storage_samples_after_start": samples,
        "sample_interval_seconds": interval,
        "scope": "one child including startup/exit; sampled physical cognitive files; no model or device accounting",
    }
