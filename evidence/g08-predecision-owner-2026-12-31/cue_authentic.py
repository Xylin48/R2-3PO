"""Measure prior exact cue-only revision on the same authentic verifier suffix."""
from pathlib import Path
import sys

from authentic_boundary import encode, inspect, replay

root, source_archive, original, cue = (Path(p).resolve() for p in sys.argv[1:])
work, initial = inspect(root/"input", source_archive, "full",
    "5f5c5f83ed9c03a71eb74b7926763199192b9e4be9d53f08f5ca71702174f769")
assert initial["inner_sha256"] == "6f5de260c1e0f0e782e1df116fb5bbbf0195d7b2e8b139105f95d989344bfb87"
assert initial["verify"] == [(63,0)] and initial["projection"]["head"] == 9334
assert initial["projection"]["current_rows_verified"]
summary = []
for n, (kind,binary) in enumerate((("original",original),("cue",cue),("cue",cue),("original",original)),1):
    trial = root/"evidence"/f"{n}-{kind}"
    result = replay(work,initial,binary,trial)
    summary.append(dict(kind=kind,cpu_ns=result["cpu_ns"],elapsed_ns=result["elapsed_ns"],
                        protected_sha256=result["after"]["protected_sha256"],
                        binary_sha256=result["binary_sha256"], build_units=result["statuses"]))
    print(encode(summary[-1]),flush=True)
assert len({row["protected_sha256"] for row in summary}) == 1
(root/"evidence"/"balanced-cue-suffix.json").write_text(encode(summary)+"\n")
