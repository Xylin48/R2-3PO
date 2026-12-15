"""Explicit case accounting for detached original-owner checkpoint runs."""
from contextlib import contextmanager
import json
from pathlib import Path
import tempfile

BOUNDARIES = (1, 2, 3, 4)
JOURNALS = ("DELETE", "WAL")
CASES = ("checkpoint_restore", "wrong_cut_refused", "verifier_refused", "continuation_replay")


def case_plan(boundaries=None):
    selected = BOUNDARIES if boundaries is None else tuple(boundaries)
    if (not selected or any(type(x) is not int or x not in BOUNDARIES for x in selected)
            or len(set(selected)) != len(selected)):
        raise ValueError("invalid seed boundaries for selected native fixture")
    return tuple((boundary, journal, case) for boundary in selected
                 for journal in JOURNALS for case in CASES)


class CheckpointEvidence:
    def __init__(self, boundaries=None, output_dir=None):
        self.plan = case_plan(boundaries)
        self.completed = 0
        self.output = None if output_dir is None else Path(output_dir).absolute()
        if self.output is not None:
            if (not self.output.is_dir() or any(p.is_symlink() for p in (self.output, *self.output.parents))
                    or any(self.output.iterdir())):
                raise ValueError("checkpoint output requires an empty regular directory")
        self._record("started", planned=self.plan)

    def _record(self, status, **fields):
        if self.output is not None:
            with (self.output / "checkpoint-cases.jsonl").open("a", encoding="utf-8") as stream:
                stream.write(json.dumps({"status": status, **fields}, sort_keys=True, allow_nan=False) + "\n")
                stream.flush()

    @contextmanager
    def directory(self, boundary):
        if self.output is None:
            with tempfile.TemporaryDirectory(prefix="r2-prepared-set-runtime-") as directory:
                yield Path(directory)
        else:
            directory = self.output / f"boundary-{boundary}"
            directory.mkdir()
            yield directory

    def passed(self, boundary, journal, case):
        key = (boundary, journal, case)
        if self.completed >= len(self.plan) or self.plan[self.completed] != key:
            raise ValueError(f"unexpected checkpoint case: {key}")
        self._record("case-passed", case=key)
        self.completed += 1

    @contextmanager
    def run(self):
        try:
            yield self
            if self.completed != len(self.plan):
                raise ValueError("checkpoint run did not complete the explicit case plan")
            self._record("passed", completed=self.completed, expected=len(self.plan))
        except BaseException as error:
            self._record("failed", completed=self.completed, expected=len(self.plan),
                         next_case=self.plan[self.completed] if self.completed < len(self.plan) else None,
                         failure={"type": type(error).__name__, "message": str(error)})
            raise
