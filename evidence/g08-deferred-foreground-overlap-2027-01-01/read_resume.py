"""Verify the cold-arm continuation and classify shared formation/reason timing."""
from collections import Counter
from contextlib import closing
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_compatibility_common import projection_ro
from r2_cognitive_host_review import verified_choices
from r2_cognitive_layout_fixture import load_manifest, read_group_tx
from r2_cognitive_prepared_cut_verification import RECEIPT
from verify_refresh_archive import extract, projection_suffix


def first_visible(samples, minimum, label):
    return next((row["elapsed_ns"] for row in samples if row[label]>=minimum),None)


if __name__ == "__main__":
    raw, pair, out = (Path(arg).resolve() for arg in sys.argv[1:4])
    assert digest(raw) == sys.argv[4]
    assert digest(pair) == "300c2018441d32a6916e6904f6971c3b97b939e9d9c256fb3b614746a5915ada"
    with zipfile.ZipFile(pair) as z:
        assert z.testzip() is None
        original = extract(z,"evidence/original/workspace/",out/"donor")
        common = extract(z,"evidence/common-deferral/workspace/",out/"donor")
        phase_root = "evidence/observed/"
        windows = [json.loads(line) for line in z.read(phase_root+"writer-windows.jsonl").splitlines()]
        obs = json.loads(z.read(phase_root+"result.json"))
        phase_models = json.loads(z.read(phase_root+"model-transcript.json"))["records"]
    with zipfile.ZipFile(raw) as z:
        assert z.testzip() is None
        work = extract(z,"workspace/",out/"resumed")
        prior = json.loads(z.read("cold-restart-readback.json"))
        samples = [json.loads(line) for line in z.read("observations.jsonl").splitlines()]
        records = json.loads(z.read("model-transcript.json"))["records"]
    initial, after = boundary(original), boundary(work)
    assert json.loads(encode(initial)) == prior["before"]
    assert json.loads(encode(after)) == prior["after"]
    assert after["counts"][0][1]>=initial["counts"][0][1]
    assert native_snapshot(original) == native_snapshot(work)
    assert not any(record["stage"]=="foreground_answer" for record in records)
    initial_projection, end_projection = initial["projection"], after["projection"]
    split = original/"cognitive-prepared"
    manifest = load_manifest(split)
    with closing(projection_ro(split/"episodic.db")) as db:
        db.execute("BEGIN")
        group = read_group_tx(db,manifest.binding,initial_projection["acknowledged"])
        assert (group.first,group.last)==(2984,2984)
    with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
        receipt = db.execute(f"SELECT digest FROM {RECEIPT} WHERE last=2984").fetchall()
        assert receipt == ([(group.digest,)] if end_projection["applied"]>=2984 else [])
        (candidate,),=db.execute("SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        got = db.execute("SELECT receipt,native_id,revision,slot FROM ci_extended_assessment WHERE version>20 ORDER BY receipt").fetchall()
    choices = list(verified_choices(records,candidate,18,defer=True))
    for (rid,event,revision,slot), (_,request,_,answer) in zip(got,choices):
        assert slot == answer["extended_review"]["slot"]
        assert [(r["native_event"],r["source_revision"]) for r in request["utterances"] if r["slot"]==slot] == [(event,revision)]
    assert len(choices)>=len(got)
    launch_clock = obs["observer_start_ns"]
    final_reply = round(windows[-1]["replied"]*1e9)
    first_send = round(windows[0]["sent"]*1e9)
    result_by_window = Counter()
    first_reasoning = min(row["request_elapsed_ns"] + launch_clock for row in phase_models if row["stage"]=="concept_reasoning")
    for record in phase_models:
        t = record["request_elapsed_ns"] + launch_clock
        label = "foreground-burst" if first_send<=t<=final_reply else "before-burst" if t<first_send else (
            "after-burst-before-first-reason" if t<first_reasoning else "after-first-reason")
        result_by_window[(label,record["stage"])]+=1
    report=dict(original_group_sha256=group.digest.hex(),native_target_receipt=bool(receipt),records=len(records),
                resumed_model_stages=[r["stage"] for r in records],new_review_receipts=got, final=after,
                projection_suffix=projection_suffix(work,boundary(common)["projection"],end_projection),
                ack_visible_ns=first_visible(samples,2984,"ack"),twenty_reviews_visible_ns=first_visible(samples,20,"count"),
                resumed_endpoint=prior["endpoint"], earlier_model_requests_by_window=[[a,b,c] for (a,b),c in sorted(result_by_window.items())])
    (out/"independent-cold-overlap-readback.json").write_text(encode(report)+"\n")
    print(encode(report))
