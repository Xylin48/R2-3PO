"""Independently reconcile the actual writer, scheduler and durable model boundaries."""
from collections import Counter
from contextlib import closing
import json
from pathlib import Path
import statistics
import sys
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode, inventory
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import deferred_restart_snapshot, verified_choices
from summarize_refresh import payloads, read_events
from verify_refresh_archive import extract, projection_suffix


def positive_overlap(a, b, c, d):
    return max(0, min(b, d) - max(a, c))


def arm(root, original, entry, recorded_entry):
    work = root/"workspace"
    result = json.loads((root/"result.json").read_text())
    after = boundary(work)
    assert result["boundary"] == json.loads(encode(after))
    before_rows, generation = native_snapshot(original)
    after_rows, ending_generation = native_snapshot(work)
    assert generation == ending_generation and all(after_rows[k] == row for k, row in before_rows.items())
    windows = [json.loads(row) for row in (root/"writer-windows.jsonl").read_text().splitlines()]
    transcripts = json.loads((root/"model-transcript.json").read_text())["records"]
    actual_foreground = [r for r in transcripts if r["stage"] == "foreground_answer"]
    assert all(window["offered"] <= window["acquired"] <= window["committed"] for window in windows)
    added = set(after_rows) - set(before_rows)
    written = {id_ for window in windows for id_ in window["ids"]}
    assert written <= added and all(after_rows[k][-2].startswith("Mixed workload appended observation") for k in written)
    assert all(int(after_rows[window["ids"][0]][-2][-9:-1]) == window["turn"] + 2 for window in windows)
    for turn, record in enumerate(actual_foreground):
        assert record["request"]["messages"][-1]["content"] == f"Mixed adoption fixture pass 1 turn {turn}"
        assert record["request"]["options"]["num_ctx"] == 8192
    assert all(after_rows[k][-2].startswith("Mixed adoption fixture pass 1 turn") for k in added - written)
    with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
        (candidate,), = db.execute("SELECT DISTINCT candidate FROM ci_formation_result WHERE candidate IS NOT NULL").fetchall()
    choices = list(verified_choices(transcripts,candidate,18,defer=True))
    assert len(choices) == result["original_oracle_responses"]
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        new_receipts = db.execute("SELECT id,version,note FROM ci_concept_reasoning WHERE id>17 ORDER BY id").fetchall()
        stages = db.execute("SELECT receipt,native_id,revision,slot FROM ci_extended_assessment WHERE receipt>17 ORDER BY receipt").fetchall()
    assert len(new_receipts) == len(stages) <= len(choices)
    for (rid, _, note), (arid,event,revision,slot), (_,request,_,answer) in zip(new_receipts,stages,choices):
        assert rid == arid and note == answer["note"] and slot == answer["extended_review"]["slot"]
        assert [(u["native_event"],u["source_revision"]) for u in request["utterances"] if u["slot"]==slot] == [(event,revision)]
    assert result["exit"] == 0
    assert len(windows) <= 32
    assert len(added) == len(written) + len(actual_foreground)
    assert all(r["response"] is not None for r in actual_foreground)
    transport = [{k:v for k,v in r.items() if k!="request_elapsed_ns"} for r in transcripts]
    from hashlib import sha256
    result["transport_sha256"] = sha256(encode(transport).encode()).hexdigest()
    log = root/"native.log"
    lines = log.read_text(errors="replace").splitlines()
    assert not any(word in line for word in ("ERROR: AddressSanitizer","LeakSanitizer","runtime error:") for line in lines)
    def duration(window, first, last):
        return max(0, window[last]-window[first])
    served = [w for w in windows if w["replied"] is not None]
    result["foreground"] = dict(written=len(written),replied=len(served),transport=len(actual_foreground),
                                outstanding=len(windows)-len(served))
    result["writer"] = dict(
        acquired_overlap_count=sum(positive_overlap(w["acquired"],w["committed"],w["sent"],w["replied"])>0 for w in served),
        acquired_total_ms=1000*sum(duration(w,"acquired","committed") for w in windows),
        acquisition_total_ms=1000*sum(duration(w,"offered","acquired") for w in windows),
        max_acquisition_ms=1000*max((duration(w,"offered","acquired") for w in windows),default=0),
        acquired_overlap_ms=1000*sum(positive_overlap(w["acquired"],w["committed"],w["sent"],w["replied"]) for w in served),
        last_reply_ns=round(served[-1]["replied"]*1e9) if served else None)
    if root.name == "observed":
        trace = read_events(log)
        waits = [list(map(int,row)) for row in payloads(lines,"G08_WAIT")]
        assert waits and all(a<=b and n>0 for a,b,n in waits)
        commits = [list(map(int,row)) for row in payloads(lines,"G08_REASON_COMMIT")]
        assert [(thread, version) for _,thread,version in commits] == [(1,v) for _,v,_ in new_receipts]
        model_calls = [int(row[0]) for row in payloads(lines,"G08_REASON_START")]
        returns = [list(map(int,row)) for row in payloads(lines,"G08_REASON_RETURN")]
        assert len(model_calls)==len(returns) and all(a<=b[0] for a,b in zip(model_calls,returns,strict=True))
        last = result["writer"]["last_reply_ns"]
        begin = round(windows[0]["sent"]*1e9)
        assert last is not None
        # Intersect cumulative waits with the actual foreground burst wall-clock range.
        observed_wait = sum(positive_overlap(a,b,begin,last) for a,b,_ in waits)
        overlapping_waits = [(a,b,n) for a,b,n in waits if positive_overlap(a,b,begin,last)]
        refresh = [r for r in trace["refresh"] if begin<=r[0]<=last]
        gate_states = [list(map(int,row)) for row in payloads(lines,"G08_REASON_GATE")]
        assert len(trace["gate"]) == len(gate_states)
        phase_gate = Counter()
        for row, details in zip(trace["gate"],gate_states,strict=True):
            clock, thread, status, *_ = row
            assert (thread,status) == tuple(details[:2])
            window = "burst" if begin<=clock<=last else "before" if clock<begin else "after"
            state = "unselected" if thread==0 else "refresh" if status==0 else "ready" if status==1 else "other"
            phase_gate[(window,state,details[-1])] += 1
        result["overlap"] = dict(trace=trace, requested_pause_ms=sum(row[2] for row in waits),
            observed_pause_ns=sum(b-a for a,b,_ in waits), wait_count=len(waits),
            burst_first_send_ns=begin, burst_last_reply_ns=last,
            burst_actual_wait_ns=observed_wait, burst_intersecting_waits=len(overlapping_waits),
            burst_refresh_advances=sum(r[4]-r[3] for r in refresh),
            burst_earned_advances=sum(r[6]==1 and r[4]>r[3] for r in refresh),
            burst_reason_attempts=sum(begin<=t<=last for t in model_calls),
            reasoning_gate_by_window=[[window,state,due,count] for (window,state,due),count in sorted(phase_gate.items())],
            ready_to_first_reason_ns=(model_calls[0]-trace["first_ready_ns"]) if model_calls and trace["first_ready_ns"] else None,
            foreground_end_to_first_reason_ns=model_calls[0]-last if model_calls else None,
            model_start_return_ns=[[a,*b] for a,b in zip(model_calls,returns,strict=True)],commits=commits)
    result["projection_suffix"] = projection_suffix(work,entry["projection"],after["projection"]) if entry["projection"]["current_rows_verified"] else None
    result["writer_windows"] = windows
    result["reconciled_start_deferral_receipt"] = recorded_entry["receipt"]
    return result


if __name__ == "__main__":
    raw, out = (Path(v).resolve() for v in sys.argv[1:3])
    assert digest(raw) == sys.argv[3]
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        donor = extract(archive,"evidence/common-deferral/",out/"donor")
        early = json.loads((donor/"deferral.json").read_text())
        original = donor/"workspace"
        entry = boundary(original)
        recorded = json.loads(archive.read("evidence/common-entry.json"))
        assert inventory(original) == recorded
        with closing(db_ro(original/"cognitive-workspace.db")) as db:
            db.execute("BEGIN")
            assert deferred_restart_snapshot(db,1,early["candidate"],18,bytes.fromhex(early["generation"])) == early
        result = {}
        for label in ("original","observed"):
            folder = extract(archive,f"evidence/{label}/",out/"arms")
            result[label] = arm(folder,original,entry,early)
    (out/"independent-foreground-overlap.json").write_text(encode(result)+"\n")
    for label, record in result.items():
        print(label,encode({k:v for k,v in record.items() if k not in ("writer_windows","overlap")}))
        if "overlap" in record:
            print(label,encode({k:v for k,v in record["overlap"].items() if k!="trace"}))
