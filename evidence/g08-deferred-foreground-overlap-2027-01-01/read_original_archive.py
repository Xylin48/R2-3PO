"""Bind original four-file model offers to the actual committed workspace receipts."""
from collections import Counter
from contextlib import closing
import hashlib
import io
import json
from pathlib import Path
import re
import sqlite3
import statistics
import sys
import tarfile
import zipfile

from r2_cognitive_host_review import verified_choices


def metrics(stamps):
    gaps = [round((b - a) / 1e9, 9) for a, b in zip(stamps, stamps[1:])]
    return dict(count=len(stamps), first_s=stamps[0]/1e9, last_s=stamps[-1]/1e9,
                interval_median_s=statistics.median(gaps) if gaps else None,
                interval_min_s=min(gaps,default=None), interval_max_s=max(gaps,default=None))


def analyze(raw, out):
    cases = {
        "17605560408": ("e65943843b926eb33d4e1f57059bcea180e643ab0a7d1c1c8c08301a9d254253",
                        "eb6159bd9f7e380855a9f7f45b648ba544f2d64f040dcd2faf5862dc764421e0", "matched/run/", 134, 0),
        "17601321565": ("26aee359299ac68e4dc62440eb2039b3a4b55ed8e4a4af8755080e0954e58e22",
                        "2440c093ecc2e5b4c3e7aa435b9003af5a9c0c382cb3ee7a7c53816ae84601c3", "run/", 135, 1),
        "17600365410": ("f629e62493d9c7b59518726e42e5b614b51fda5db59dcca68e45deeca3ec3dc3",
                        "e93ae27b55917ee039df6185e06bc32c32781d6f3c611f2d85e01289fde44917", "run/", 60, 0),
    }
    outer_sha, inner_sha, prefix, review_receipts, later_receipts = cases[raw.stem]
    assert hashlib.sha256(raw.read_bytes()).hexdigest() == outer_sha
    with zipfile.ZipFile(raw) as z:
        assert z.testzip() is None and len(z.namelist()) == 1 and z.namelist()[0].endswith(".tar.xz")
        inner = z.read(z.namelist()[0])
    assert hashlib.sha256(inner).hexdigest() == inner_sha
    base = prefix+"deferred-review/four-file/"
    with tarfile.open(fileobj=io.BytesIO(inner)) as arc:
        source_revision = arc.extractfile("revision").read().decode().strip()
        events = json.load(arc.extractfile(base+"model-transcript.json"))["records"]
        logs = [arc.extractfile(base+f"phase-{i}.log").read().decode(errors="replace") for i in (0, 1)]
        bootstrap = json.load(arc.extractfile(prefix+"common-6/common.json"))["bootstrap"]["native_base"]
        workspace = base + "workspace/cognitive-workspace.db"
        for name in filter(None, (arc.getmember(workspace), *[m for m in arc.getmembers()
                                                         if m.name in (workspace+"-wal", workspace+"-journal")])):
            (out / Path(name.name).name).write_bytes(arc.extractfile(name).read())
    over = []
    with closing(sqlite3.connect((out/"cognitive-workspace.db").absolute().as_uri()+"?mode=ro", uri=True)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not db.execute("PRAGMA foreign_key_check").fetchall()
        (candidate,), = db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
        reasoning = db.execute("SELECT id,version,wait,note FROM ci_concept_reasoning ORDER BY id").fetchall()
        marks = [int(m) for log in logs for m in re.findall(r"Concept thread 1 checkpoint (\d+) committed\.",log)]
        assert len(reasoning) == len(marks) == review_receipts + later_receipts
        reasoning, marks = reasoning[:review_receipts], marks[:review_receipts]
        offers = list(verified_choices(events,candidate,bootstrap,defer=True))
        assert len(offers) == len(reasoning)
        for (receipt,version,waiting,note),(rec,request,stage,answer),mark in zip(reasoning,offers,marks,strict=True):
            assert (version,note,waiting) == (mark,answer["note"],int(answer["wait"]))
            if "extended_review" in answer:
                a = answer["extended_review"]
                table = "ci_extended_deferred_v1" if a["kind"] == "defer" else "ci_extended_assessment"
                (event,revision,slot), = db.execute(f"SELECT native_id,revision,slot FROM {table} WHERE receipt=?",(receipt,)).fetchall()
                assert slot == a["slot"]
                observed, = [r for r in request["utterances"] if r["slot"] == slot]
                assert (event,revision) == (observed["native_event"],observed["source_revision"])
                kind = "deferral" if a["kind"] == "defer" else f"pass-{stage['review_pass']}"
            elif answer.get("extended_retry") is True:
                assert db.execute("SELECT prior_done,prior_deferred FROM ci_extended_retry_v1 WHERE receipt=?",(receipt,)).fetchall() == [(52,1)]
                kind = "retry"
            elif "knowledge" in answer:
                assert db.execute("SELECT receipt,seal FROM ci_extended_decision_v1 WHERE receipt=?", (receipt,)).fetchone() == (
                    receipt,bytes.fromhex(answer["knowledge"]["seal"]))
                kind = "adoption"
            else:
                assert "extended_synthesis" in answer
                (start,through), = db.execute("SELECT from_count,through_count FROM ci_extended_synthesis WHERE receipt=?",(receipt,)).fetchall()
                assert start == stage["integrated_rationales"] and start < through <= 53
                kind = "synthesis"
            over.append(dict(receipt=receipt,checkpoint=version,kind=kind,phase=rec["phase"],
                             timestamp_ns=rec["request_elapsed_ns"],effective=rec["request"]["options"]))
    assert sum(Counter(row["kind"] for row in over).values()) == review_receipts
    fg = [r for r in events if r["stage"]=="foreground_answer" and r["phase"]=="restart_process"
          and r["request"]["messages"][-1]["content"].startswith("Mixed adoption fixture pass 1 turn ")]
    assert [r["request"]["messages"][-1]["content"] for r in fg] == [f"Mixed adoption fixture pass 1 turn {n}" for n in range(32)]
    assert all(r["response"] is not None for r in fg)
    timing = {}
    classes = sorted(set((row["phase"], row["kind"]) for row in over))
    for phase,kind in classes:
        timing[phase+"/"+kind] = metrics([o["timestamp_ns"] for o in over if o["phase"]==phase and o["kind"]==kind])
    result = dict(source_revision=source_revision, later_receipts=later_receipts, offers=over, summary=timing, foreground_requests=metrics([r["request_elapsed_ns"] for r in fg]),
                  first_restart_reason_after_last_foreground_s=(min(o["timestamp_ns"] for o in over if o["phase"]=="restart_process")-
                                                                fg[-1]["request_elapsed_ns"])/1e9)
    (out/"original-deferred-receipt-timeline.json").write_text(json.dumps(result,indent=2)+"\n")
    print(json.dumps({k:v for k,v in result.items() if k!="offers"},indent=2))


if __name__ == "__main__":
    paths = tuple(Path(v).resolve() for v in sys.argv[1:])
    paths[1].mkdir(parents=True,exist_ok=True)
    analyze(*paths)
