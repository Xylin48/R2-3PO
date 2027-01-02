"""Independently reopen stopped review stores, original receipts and native scheduler traces."""
from collections import Counter
from contextlib import closing
import json
from pathlib import Path
import sys
import zipfile

from auth_second import authenticate
from authentic_boundary import boundary, db_ro, digest, encode
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import verified_choices
from r2_cognitive_prepared_cut_verification import RECEIPT
from r2_cognitive_workload_progress import progress
from run_second import preserved
from summarize_refresh import payloads, read_events
from verify_refresh_archive import extract, projection_suffix
from read_choice import parse


def matches_non_shm(a,b):
    return {k:v for k,v in a.items() if not k.endswith("-shm")}=={k:v for k,v in b.items() if not k.endswith("-shm")}


def observation(path, marker, cutoff):
    listing=[json.loads(line) for line in path.read_text().splitlines()]
    return next((row["at_ns"] for row in listing if row[marker]>=cutoff),None)


def clocks(log):
    trace=read_events(log)
    lines=log.read_text(errors="replace").splitlines()
    gates=trace["gate"]
    refresh=trace["refresh"]
    attempts=[int(row[0]) for row in payloads(lines,"G08_REASON_START")]
    waits=[list(map(int,row)) for row in payloads(lines,"G08_WAIT")]
    reasons=payloads(lines,"G08_FORM_PATH")
    ticks=parse(lines)
    assert len(gates)==len(payloads(lines,"G08_REASON_GATE"))
    starts=[]
    for row in refresh:
        if row[3]==0:
            starts.append([])
        starts[-1].append(row)
    rounds=[]
    for i,tick in enumerate(ticks):
        if tick["due"] and tick["ready"]:
            end=ticks[i+1]["clock"] if i+1<len(ticks) else float("inf")
            paths=[label for at,label in reasons if tick["clock"]<=int(at)<end]
            rounds.append(dict(v=tick["version"],first=tick["first"],used=tick["used"],
                               chosen=tick["chosen"],formation=tick["formation"],formation_paths=paths,
                               observed_reason_status=tick["status_events"]))
    previous=-1
    readiness=[]
    for attempt in attempts:
        ready=next((row[0] for row in gates if previous<row[0]<=attempt and row[1]>0 and row[2]==1),None)
        readiness.append(attempt-ready if ready is not None else None)
        previous=attempt
    return dict(source_advances=trace["advances"],ordinary=trace["ordinary"],earned=trace["earned"],scopes=trace["scopes"],
                per_selection=[dict(version=batch[0][2],advances=sum(row[4]-row[3] for row in batch),
                                    complete=batch[-1][4]==batch[-1][5],
                                    first_to_last_ns=batch[-1][0]-batch[0][0]) for batch in starts],
                gate_counts=trace["gate_counts"],requested_sleep_ms=sum(row[2] for row in waits),
                actual_sleep_ns=sum(row[1]-row[0] for row in waits),ready_to_reason_ns=readiness,
                ready_due_rounds=rounds,formation_return_paths=Counter(label for _,label in reasons))


def original_claim(work):
    with closing(db_ro(work/"cognitive-queue.db")) as db:
        rows=db.execute("SELECT id,native_id,revision,state,episode,observation FROM ci_job WHERE native_id=381 "
                        "AND owner=2 AND method=1 ORDER BY id").fetchall()
    return {"queue_rows":rows,"independent_delivery":progress(work,{"original_claim":{381}},
               trace_cohorts=("original_claim",),prepared_layout=True)["event_stages"][381]}


def verify_arm(arm, original, info):
    result=json.loads((arm/"result.json").read_text())
    work=arm/"workspace"
    final=boundary(work)
    assert result["after"]==json.loads(encode(final)) and result["exit"]==0
    assert preserved(work)==preserved(original) and native_snapshot(work)==native_snapshot(original)
    assert matches_non_shm(info["recovered_inventory"],result["entry_pin"])
    records=json.loads((arm/"model-transcript.json").read_text())["records"]
    assert all(row["stage"] not in ("foreground_answer","retrieval_planner") for row in records)
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        (candidate,),=db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
        rows=db.execute("SELECT receipt,ordinal,native_id,revision,slot FROM ci_extended_assessment "
                        "WHERE start_version=56 AND ordinal>6 ORDER BY ordinal").fetchall()
    choices=list(verified_choices(records,candidate,info["native_base"],defer=True))
    assert len(rows)<=len(choices)==result["exact_scripted_responses"]
    for (receipt,ordinal,event,revision,slot),(_,request,stage,answer) in zip(rows,choices):
        assert ordinal==stage["visited_roots"]+1 and slot==answer["extended_review"]["slot"]
        assert [(u["native_event"],u["source_revision"]) for u in request["utterances"] if u["slot"]==slot]==[(event,revision)]
    group=info["pending"]
    with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
        target=db.execute(f"SELECT digest FROM {RECEIPT} WHERE first=? AND last=?",(group["first"],group["last"])).fetchall()
    assert target==([(bytes.fromhex(group["digest"]),)] if final["projection"]["applied"]>=7592 else [])
    start_at_ack=dict(info["state"]["projection"],head=info["state"]["projection"]["acknowledged"])
    projection=projection_suffix(work,start_at_ack,final["projection"])
    log=arm/"native.log"
    report=dict(endpoint=result["endpoint"],native=final,actual_model_stages=Counter(r["stage"] for r in records),
                verified_new_assessments=rows,receipt_visible_ns=observation(arm/"samples.jsonl","ack",7592),
                three_new_visible_ns=observation(arm/"samples.jsonl","second_pass",9),projection=projection,
                binary_sha256=result["binary_sha256"],prior_claim_fate=original_claim(work))
    if "observed" in result["scope"]:
        report["clocks"]=clocks(log)
    return report


def verify_journal(archive,work,info,original):
    report=json.loads(archive.read("result.json"))
    assert report["input_files"]==info["raw_inventory"]
    samples=json.loads(archive.read("samples.json"))
    witness=next((row["at_ns"] for row in samples if not row["journal_exists"] and row["ack"]>=7592),None)
    assert report["exit"]==0
    data=dict(endpoint=report["endpoint"],journal_present_at_launch=True,first_ack_without_journal_ns=witness)
    if "native_state" in report:
        assert native_snapshot(work)==native_snapshot(original)
        state=boundary(work)
        assert json.loads(encode(state))==report["native_state"]
        with closing(db_ro(work/"cognitive-prepared/knowledge.db")) as db:
            target=db.execute(f"SELECT digest FROM {RECEIPT} WHERE first=7591 AND last=7592").fetchall()
        assert target==([(bytes.fromhex(info["pending"]["digest"]),)] if state["projection"]["applied"]>=7592 else [])
        data["native"]=state
        data["prior_claim_fate"]=original_claim(work)
    return data


if __name__=="__main__":
    original_archive,executed,out=(Path(x).resolve() for x in sys.argv[1:4])
    assert digest(executed)==sys.argv[4]
    kind=sys.argv[5]
    original,info=authenticate(original_archive,out/"input")
    prior_claim=original_claim(original)
    assert prior_claim["queue_rows"][0][1:4]==(381,1,2)
    report={"input_prior_claim":prior_claim}
    with zipfile.ZipFile(executed) as archive:
        assert archive.testzip() is None
        if kind=="journal":
            work=extract(archive,"workspace/",out/"result")
            report["native-original-journal"]=verify_journal(archive,work,info,original)
        else:
            names=("historical-observed",) if kind=="historical" else ("historical","later-clean","later-observed")
            pin=json.loads(archive.read("authenticated-input.json"))
            assert pin["raw_inventory"]==info["raw_inventory"]
            for name in names:
                arm=extract(archive,name+"/",out/"result")
                if (arm/"result.json").exists():
                    report[name]=verify_arm(arm,original,info)
                else:
                    report[name]={"driver_failure":(arm/"driver-error.txt").read_text() if (arm/"driver-error.txt").exists() else "result absent"}
    (out/(kind+"-readback.json")).write_text(encode(report)+"\n")
    print(encode(report))
