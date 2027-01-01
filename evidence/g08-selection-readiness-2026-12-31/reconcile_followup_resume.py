"""Recheck the preserved native follow-up event and its exact queue receipt."""
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import boundary, digest, encode
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_layout_fixture import layout_flags
from r2_cognitive_mixed_extended import CROWDED_FEEDBACK_QUERY, feedback_delivery
from r2_cognitive_mixed_workload import progress
from verify_refresh_archive import extract, projection_suffix


if __name__ == "__main__":
    raw, previous, out = (Path(arg).resolve() for arg in sys.argv[1:4])
    assert digest(raw) == sys.argv[4]
    assert digest(previous) == "3df26b58e9f7687394f62931c7709eff24df785ca0a6b754ca06865aebd0bcc1"
    with zipfile.ZipFile(previous) as archive:
        assert archive.testzip() is None
        initial = extract(archive, "workspace/", out / "earlier")
        feedback = json.loads(archive.read("downstream-readback.json"))["feedback"]
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        stop = extract(archive, "workspace/", out / "reopened")
        producer = json.loads(archive.read("reopened-followup-readback.json"))
        observed = json.loads(archive.read("reopened-live-drain.json"))
        records = json.loads(archive.read("model-transcript.json"))["records"]
    corpus, generation = native_snapshot(initial)
    assert len(corpus) == 4232 and native_snapshot(stop) == (corpus, generation)
    assert feedback_delivery(stop, generation, 1, 4315, CROWDED_FEEDBACK_QUERY, layout="four-file") == feedback
    cohorts = {"followup": {4316}, "earlier_foreground": {4315}}
    flags = layout_flags("four-file")
    entry = progress(initial, cohorts, **flags, trace_cohorts=("followup",))
    final = progress(stop, cohorts, **flags, trace_cohorts=("followup",))
    assert json.loads(encode(entry)) == producer["initial"] and json.loads(encode(final)) == producer["after"]
    start_cut, final_cut = boundary(initial)["projection"], boundary(stop)["projection"]
    assert final_cut == producer["verified_projection"] and len(records) == producer["new_model_requests"]
    assert producer["completed_live"] == observed["complete_at_last_sample_within_deadline"]
    if producer["completed_live"]:
        assert final["event_stages"][4316]["acknowledged"]
    report = dict(entry=entry, final=final, projection=final_cut, suffix=projection_suffix(stop, start_cut, final_cut),
                  timed_first_observation=observed["event_stages"]["4316"], completed_live=producer["completed_live"],
                  model_requests=len(records), child_exit=producer["returncode"], feedback_receipt=feedback)
    (out / "independent-followup-resume-readback.json").write_text(encode(report) + "\n")
