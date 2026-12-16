"""Shared V40 CLI contract; the parent owns requested workload configuration."""
import argparse
import math
from pathlib import Path

from r2_cognitive_workload_scenarios import HISTORICAL


def parse_workload_args(argv=None, *, description=None):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--history", type=int, default=4096)
    parser.add_argument("--turns", type=int, default=32)
    parser.add_argument("--batch", type=int, default=4)
    parser.add_argument("--context", type=int, default=8192)
    parser.add_argument("--drain-seconds", type=float, default=60)
    parser.add_argument("--drain-observer", choices=("poll", "endpoints", "paired"), default="poll",
                        help="Paired: compare frequent vs endpoint-only reads in equal fixed drain windows")
    parser.add_argument("--drain-interval", type=float, default=.25,
                        help="Seconds between frequent drain samples; endpoints performs only boundary reads")
    parser.add_argument("--concurrent-writes", action="store_true",
                        help="Offer a separate native write transaction during each foreground turn")
    parser.add_argument("--repeat", type=int, default=1, help="Number of isolated trials per mode")
    parser.add_argument("--sqlite-profile", action="store_true",
                        help="instrument selected SQLite connections in both builds; measure separately from uninstrumented latency trials")
    parser.add_argument("--resource-baseline-window", action="store_true",
                        help="observe disabled idle process over the same requested drain duration; use paired fixed windows for comparison")
    parser.add_argument("--restart-before-drain", action="store_true",
                        help="Restart the executable between the foreground workload and backlog drain")
    parser.add_argument("--restart-foreground", action="store_true",
                        help="Exercise three matched foreground probes after restart, before drain")
    parser.add_argument("--scenario-mix", action="store_true",
                        help="Exercise six kinds of conversation and retain actual model-input evidence")
    parser.add_argument("--layout-matrix", action="store_true",
                        help="compare disabled, one-, three- and four-file hosts from a common initialized snapshot")
    parser.add_argument("--output-dir",
                        help="Existing empty private directory for exact trials, logs, stores and progress evidence")
    args = parser.parse_args(argv)
    if args.restart_foreground and not (args.restart_before_drain and args.scenario_mix):
        parser.error("--restart-foreground requires --restart-before-drain and --scenario-mix")
    if args.scenario_mix and (args.history < len(HISTORICAL) or args.turns < 6):
        parser.error("scenario mix requires at least two historical rows and six foreground turns")
    if args.resource_baseline_window and args.drain_observer not in ("paired", "endpoints"):
        parser.error("--resource-baseline-window requires a fixed-window observer")
    if (min(args.history, args.turns, args.batch, args.context, args.repeat) <= 0 or
            not math.isfinite(args.drain_seconds) or args.drain_seconds < 0 or
            not math.isfinite(args.drain_interval) or args.drain_interval <= 0):
        parser.error("positive workload sizes/observer interval and nonnegative drain time required")
    if args.output_dir is not None:
        output = Path(args.output_dir).absolute()
        if (not output.is_dir() or any(p.is_symlink() for p in (output, *output.parents))
                or any(output.iterdir())):
            parser.error("--output-dir requires an existing empty regular directory")
        args.output_dir = str(output)
    return args
