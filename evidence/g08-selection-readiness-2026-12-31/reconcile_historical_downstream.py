"""Verify attributed feedback and disputed recall from the stopped native archive."""
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import boundary, digest, encode
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_layout_fixture import layout_flags, projection_receipt
from r2_cognitive_mixed_extended import (
    CROWDED_FEEDBACK_QUERY, DISPUTED_QUERY, feedback_delivery, verify_feedback_model_input,
)
from r2_cognitive_mixed_workload import progress
import r2_offline_conversation_integration as fixture
from verify_refresh_archive import extract, projection_suffix


if __name__ == "__main__":
    raw, donor, output = (Path(arg).resolve() for arg in sys.argv[1:4])
    assert digest(raw) == sys.argv[4]
    assert digest(donor) == "4d60015e0f92a588f47b6b3435835dfa3ae230dbea5094f877c1fc96a512cc56"
    with zipfile.ZipFile(donor) as archive:
        assert archive.testzip() is None
        before = extract(archive, "control/workspace/", output / "input")
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        work = extract(archive, "workspace/", output / "observed")
        producer = json.loads(archive.read("downstream-readback.json"))
        log = archive.read("native.log").decode(errors="replace")
        records = json.loads(archive.read("model-transcript.json"))["records"]
    original_rows, generation = native_snapshot(before)
    rows, ending_generation = native_snapshot(work)
    assert ending_generation == generation
    assert all(rows.get(event) == row for event, row in original_rows.items())
    added = {event: row[-2:] for event, row in rows.items() if event not in original_rows}
    start = projection_receipt(before, require_current=True, verify_current_rows=True)
    stop = boundary(work)["projection"]
    assert stop == producer["projection"]
    report = dict(native_rows_original=len(original_rows), new_conversations=added, stopped_projection=stop,
                  projection_suffix=projection_suffix(work, start, stop), child_exit=producer["exit"],
                  diagnostics=[line for line in log.splitlines() if any(
                      mark in line for mark in ("ERROR: AddressSanitizer", "LeakSanitizer", "runtime error:"))])
    if "recall" in producer:
        recall = producer["recall"]
        assert added[recall["event"]] == (CROWDED_FEEDBACK_QUERY, fixture.REPLY)
        foreground = [r for r in records if r["stage"] == "foreground_answer"
                      and r["request"]["messages"][-1]["content"] == CROWDED_FEEDBACK_QUERY]
        (request,) = foreground
        context = "\n".join(m["content"] for m in request["request"]["messages"] if m["role"] == "system")
        assert f"Original user message: {original_rows[recall['cue']][-2]}" in context
        assert f"Original R2 response: {original_rows[recall['cue']][-1]}" in context
        report["recall"] = recall
    if "feedback" in producer:
        feedback = producer["feedback"]
        candidate = producer["recall"]["candidate"]
        assert feedback_delivery(work, generation, candidate, feedback["event"], CROWDED_FEEDBACK_QUERY,
                                 layout="four-file") == feedback
        verify_feedback_model_input([r["request"] for r in records], feedback, candidate,
                                    CROWDED_FEEDBACK_QUERY, original_rows[feedback["anchor"]][-2])
        report["feedback"] = feedback
    if "drain" in producer:
        drain = producer["drain"]
        report["timed_drain"] = {key: drain[key] for key in (
            "process_exited", "complete_at_last_sample_within_deadline", "event_stages")}
    if "disputed_followup" in producer:
        followup = producer["disputed_followup"]
        assert added[followup["event"]] == (DISPUTED_QUERY, fixture.REPLY)
        (request,) = [r for r in records if r["stage"] == "foreground_answer"
                      and r["request"]["messages"][-1]["content"] == DISPUTED_QUERY]
        context = "\n".join(m["content"] for m in request["request"]["messages"] if m["role"] == "system")
        assert f"Prior extended adoption receipt={followup['result']}; adoption=disputed prior adoption." in context
        assert "Prior integrated interpretation is not current evidence." in context
        assert "Extended adoption receipt in index=" not in context
        report["disputed_followup"] = followup
        report["cohort"] = progress(work, {"followup": {followup["event"]}},
                                    **layout_flags("four-file"), trace_cohorts=("followup",))
    (output / "independent-downstream-readback.json").write_text(encode(report) + "\n")
