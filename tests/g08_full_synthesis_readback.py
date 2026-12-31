"""Authenticate committed full synthesis and separately report stopped owner boundaries."""
from contextlib import closing
import hashlib
import io
import json
from pathlib import Path
import sqlite3
import sys
import tarfile
import traceback
import zipfile

from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import ASSESS, SYNTH, verified_choices
from r2_cognitive_layout_fixture import projection_receipt

ARMS = ("control-1", "candidate-1", "candidate-2", "control-2")

def sha(data):
    return hashlib.sha256(data).hexdigest()

def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":")).encode()

def typed_digest(*fields):
    def integer(n):
        return n.to_bytes(8, "big")
    return hashlib.sha256(b"".join(integer(x) if type(x) is int else integer(len(x))+x
                                   for x in fields)).digest()

def open_db(path):
    return closing(sqlite3.connect(path.resolve().as_uri()+"?mode=ro", uri=True))

def checkpoint(db, version, binding):
    assert db.execute("SELECT candidate,target,journal,digest FROM ci_concept_checkpoint "
                      "WHERE thread=1 AND version=?", (version,)).fetchall() == [binding], version

def reasoning(db, rid, version, note):
    assert db.execute("SELECT thread,version,polarity,status,wait,note FROM ci_concept_reasoning WHERE id=?",
                      (rid,)).fetchall() == [(1,version,0,0,0,note)], rid

def verify_pages(db, candidate, base, generation, requests, *, start=56):
    t = 1
    c, epoch, total, target, journal, review, inventory, seed = db.execute(
        "SELECT candidate,epoch,total,target,journal,review,inventory,seed FROM ci_extended_session "
        "WHERE thread=? AND start_version=?", (t,start)).fetchone()
    assert c == candidate and total == 53
    binding = (candidate,target,journal,review)
    checkpoint(db,start,binding)
    assert seed == typed_digest(b"R2-CI-extended-semantic-session-v1", t,start,c,epoch,total,
                                target,journal,review,inventory)
    rows = db.execute("SELECT ordinal,ref,receipt,version,slot,generation,native_id,observation,revision,digest,"
                      "kind,note,prior,chain FROM ci_extended_assessment WHERE thread=? AND start_version=? "
                      "ORDER BY ordinal",(t,start)).fetchall()
    assert len(rows)==53
    chains=[seed]
    prev=(0,0,0)
    for k,row in enumerate(rows,1):
        ordinal,ref,rid,version,slot,gen,native,obs,revision,digest,kind,note,prior,chain=row
        assert (ordinal,native,gen,kind,note)==(k,base+k,generation,1,ASSESS)
        assert all(a>b for a,b in zip((ref,rid,version),prev)) and 1<=slot<=3 and obs>=revision>0
        assert prior==chains[-1]
        assert chain==typed_digest(b"R2-CI-extended-assessment-v1",seed,prior,ordinal,ref,rid,version,
                                   slot,gen,native,obs,revision,digest,kind,note.encode())
        checkpoint(db,version,binding)
        reasoning(db,rid,version,"Read this root.")
        assert db.execute("SELECT generation,native_id,observation,revision,digest FROM ci_concept_reasoning_source "
                          "WHERE receipt=? AND slot=?", (rid,slot)).fetchall()==[(gen,native,obs,revision,digest)]
        chains.append(chain)
        prev=(ref,rid,version)
    pages=db.execute("SELECT receipt,version,from_count,through_count,prior_receipt,prior,"
                     "assessment_before,assessment_after,chain,note FROM ci_extended_synthesis "
                     "WHERE thread=? AND start_version=? ORDER BY from_count",(t,start)).fetchall()
    assert len(pages) == len(requests) and pages
    prior_receipt=None
    synthesis_chain=seed
    next_from=0
    for page, request in zip(pages, requests, strict=True):
        rid,ver,first,last,previous,prior,before,after,chain,note = page
        assert first==next_from and last==min(first+2,53) and (previous,prior)==(prior_receipt,synthesis_chain)
        assert rid>prev[1] and ver>prev[2] and note==SYNTH and (before,after)==(chains[first],chains[last])
        assert chain==typed_digest(b"R2-CI-extended-synthesis-v1",seed,chains[-1],rid,ver,first,last,
                                   previous or 0,prior,before,after,note.encode())
        checkpoint(db,ver,binding)
        reasoning(db,rid,ver,"Integrate this page.")
        for table in ("ci_concept_knowledge_intent","ci_extended_assessment","ci_cumulative_assessment",
                      "ci_cumulative_synthesis"):
            assert not db.execute(f"SELECT 1 FROM {table} WHERE receipt=?", (rid,)).fetchall()
        prior_receipt,synthesis_chain,next_from=rid,chain,last
        prev=(prev[0],rid,ver)
        stage = request["extended_semantic_review"]
        assert stage["integrated_rationales"] == first
        assert [(x["native_event"],x["source_revision"],x["reasoning_receipt"])
                for x in stage["next_rationales"]]==[(a[6],a[8],a[2]) for a in rows[first:last]]
    return {"pass_start":start, "verified_assessments":len(rows), "pages_at_stop":len(pages),
            "first_receipt":pages[0][0], "first_checkpoint":pages[0][1], "first_range":list(pages[0][2:4]),
            "assessment_tail":chains[-1].hex(), "first_synthesis_chain":pages[0][8].hex(),
            "synthesis_chain":synthesis_chain.hex(),
            "durable_pages":[list(page[:4]) for page in pages]}

def arm_report(archive, arm, root, base, expected_pages=27, expected_fault=False):
    prefix = arm + "/"
    status = int(archive.read(prefix+"exit-status"))
    raw = archive.read(prefix+"stopped-trial.tar.gz")
    stopped_hash = sha(raw)
    assert stopped_hash == archive.read(prefix+"stopped-trial.sha256").decode().split()[0]
    with tarfile.open(fileobj=io.BytesIO(raw)) as stopped:
        stopped.extractall(root, filter="data")
    trial = root / arm
    work = trial / "workspace"
    stop = json.loads(archive.read(prefix+"stop-state.json"))
    log = archive.read(prefix+"runner.log").decode()
    expected_message = ("injected postprocessor failure after durable capture" if expected_pages == 7
                        else "KeyError: 'integrated_rationales'")
    if expected_fault:
        assert status == 1 and log.rstrip().endswith(expected_message), (status,log[-500:])
    else:
        assert status == 0, (status,log[-500:])
    assert stop.get("native_exit_status", 0) == 0
    assert stop["counts"] == [52,53] and stop["deferrals"] == 1
    assert len(stop["pages"]) == expected_pages
    binary = sha((trial/"r2-offline-conversation").read_bytes())
    assert binary == archive.read(prefix+"binary.sha256").decode().split()[0]
    transcript = archive.read(prefix+"model-transcript.json")
    assert transcript == (trial/"model-transcript.json").read_bytes()
    assert json.loads((trial/"stop-state.json").read_bytes()) == stop
    cut = projection_receipt(work, require_current=False, verify_current_rows=True)
    databases = list(work.rglob("*.db"))
    assert len(databases) == 9
    for path in databases:
        with open_db(path) as db:
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
    native = native_snapshot(work)
    assert len(native[0]) == 4230
    records = json.loads(transcript)["records"]
    with open_db(work/"cognitive-workspace.db") as db:
        ((candidate,),) = db.execute("SELECT candidate FROM ci_extended_session WHERE thread=1 AND start_version=56").fetchall()
        verified = list(verified_choices(records,candidate,base,defer=True))
        assessments = [(r,q,s) for r,q,s,a in verified if "extended_review" in a and s["review_pass"] == 2]
        assert [s["next_native_event"] for _,_,s in assessments] == list(range(base+47,base+54))
        assessment_times = [r["request_elapsed_ns"] for r,_,_ in assessments]
        assert assessment_times == sorted(set(assessment_times))
        offers = [(r,q,s) for r,q,s,a in verified if "extended_synthesis" in a and s["review_pass"] == 2]
        assert len(offers) >= expected_pages
        offers = offers[:expected_pages]
        page = verify_pages(db,candidate,base,native[1],[q for _,q,_ in offers])
        assert page["durable_pages"] == stop["pages"]
        if expected_pages == 1:
            visibility = [{"page":stop["pages"][0],"visible_ns":stop["first_visible_ns"]}]
        else:
            visibility = stop["visibility"]
            assert len(visibility) == expected_pages
        previous_offer = assessment_times[-1]
        previous_visibility = -1
        for (record, _, stage), sample, durable in zip(offers,visibility,stop["pages"],strict=True):
            offer = record["request_elapsed_ns"]
            seen = sample["visible_ns"]
            previous_sample = sample.get("previous_sample_start_ns")
            assert sample["page"] == durable and stage["integrated_rationales"] == durable[2]
            assert previous_offer < offer <= seen and previous_visibility <= seen
            assert previous_sample is None or 0 <= previous_sample <= seen
            sample["offer_ns"] = offer
            previous_offer, previous_visibility = offer, seen
        assert db.execute("SELECT count(*) FROM ci_extended_deferred_v1").fetchone() == (1,)
        rows = db.execute("SELECT * FROM ci_extended_assessment ORDER BY thread,start_version,ordinal")
        encoded = [[v.hex() if isinstance(v,bytes) else v for v in row] for row in rows]
        assert len(encoded) == 105
        assessment_digest = sha(json.dumps(encoded,separators=(",",":")).encode())
        for _, request, stage in assessments:
            slot = stage["assessment_slot"]
            match, = [u for u in request["utterances"] if u["slot"] == slot]
            assert db.execute("SELECT revision,slot FROM ci_extended_assessment WHERE thread=1 AND start_version=56 AND native_id=?",
                              (match["native_event"],)).fetchall() == [(match["source_revision"],slot)]
    with open_db(work/"cognitive-prepared/knowledge.db") as db:
        sweep = db.execute("SELECT phase,total,visited,checked,current,current_text,hex(catalog_digest) "
                           "FROM ci_inventory_native_pass WHERE candidate=?", (candidate,)).fetchall()
    boundary = independent_boundary(work, page, verified, trial)
    native_log = archive.read(prefix+"continued.log").decode(errors="replace")
    assert "ERROR: AddressSanitizer" not in native_log and "runtime error:" not in native_log
    assert "LeakSanitizer" not in native_log
    scheduler, = [line for line in native_log.splitlines() if "[R2 Prepared Scheduler]" in line]
    fields = dict(item.split("=") for item in scheduler.split("] ",1)[1].split())
    return {"exit_status":status,"stopped_archive_sha256":stopped_hash,"binary_sha256":binary,
            "integrity_fk_pairs":len(databases),"projection":cut,"native_sweep":sweep,
            "assessment_rows_sha256":assessment_digest,"page":page,"visibility":visibility,"boundary":boundary,
            "scheduler":{key:int(value) for key,value in fields.items()},
            "effective_transport_sha256":sha(canonical([{k:v for k,v in r.items() if k!="request_elapsed_ns"}
                                                        for r in records]))}, native


def independent_boundary(work, page, verified, trial):
    """Stopped role checks are independent of the live observer's classifications."""
    with open_db(work/"cognitive-workspace.db") as db:
        audit = db.execute("SELECT hex(synthesis),visited,assessed,through_count FROM ci_extended_audit_cursor WHERE thread=1").fetchall()
        manifests = db.execute("SELECT hex(m.id),m.position,hex(m.seal),v.position,v.verified FROM ci_extended_manifest_v1 m LEFT JOIN ci_extended_verify_v1 v ON v.manifest=m.id").fetchall()
        decisions = db.execute("SELECT d.workspace,d.receipt,d.manifest,d.seal,d.operation,d.state,r.thread,r.version,d.note,r.note,r.wait FROM ci_extended_decision_v1 d JOIN ci_concept_reasoning r ON r.id=d.receipt WHERE r.thread=1").fetchall()
        for d in decisions:
            assert d[8]==d[9]=="Accept the scoped pattern as revisable." and d[10]==1
            assert d[1]>page["durable_pages"][-1][0] and d[7]>page["durable_pages"][-1][1]
            assert any(m[0]==d[2].hex().upper() and m[2]==d[3].hex().upper() and m[4]==1 for m in manifests)
            assert any(a.get("knowledge",{}).get("seal")==d[3].hex() for _,_,_,a in verified)
    with open_db(work/"cognitive-prepared/knowledge.db") as db:
        published = db.execute("SELECT workspace,receipt,manifest,seal,operation,thread,version,slots FROM ci_extended_result_v1 WHERE thread=1").fetchall()
        proofs = db.execute("SELECT manifest,sources,chain,proof FROM ci_extended_delivery_proof_v1").fetchall()
        for p in published:
            assert any(p[:5]==d[:5] and p[5:7]==d[6:8] for d in decisions), p[1]
        for d in decisions:
            if d[5]==2:
                assert any(p[:5]==d[:5] and p[5:7]==d[6:8] for p in published)
                assert any(p[0]==d[2] and p[1]>0 for p in proofs)
    def enc(rows):
        return [[v.hex() if isinstance(v,bytes) else v for v in row] for row in rows]
    boundary = json.loads((trial/"boundary-stopped.json").read_text())
    assert boundary["process_bound_s"]==600 and boundary["post_synthesis_bound_s"]==180
    for sample in boundary["live_samples"]:
        assert sample["workspace_sample_ns"][0] <= sample["workspace_sample_ns"][1] <= sample["knowledge_sample_ns"][1]
        assert [p[:4] for p in sample["pages"]]==page["durable_pages"]
        assert sample["pages"][-1][4].lower()==page["synthesis_chain"]
    return {"audit":audit,"audit_matching_tail":[r for r in audit if r[0].lower()==page["synthesis_chain"]],
            "manifests":manifests,"decisions":enc(decisions),"published":enc(published),"proofs":enc(proofs),
            "attributed_use":"not tested: no new native query injected", "boundary_observation":boundary}


def partial_capture(raw, arm):
    captured = {}
    for name in ("exit-status", "stop-state.json", "boundary-stopped.json", "stopped-trial.sha256", "binary.sha256"):
        try:
            content = raw.read(arm + "/" + name).decode()
            captured[name] = json.loads(content) if name.endswith(".json") else content.strip()
        except (KeyError, ValueError):
            continue
    return captured


def main():
    import argparse
    cli = argparse.ArgumentParser()
    cli.add_argument("archive", type=Path)
    cli.add_argument("input_workspace", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("native_base", type=int)
    cli.add_argument("--check-first-page", action="store_true")
    cli.add_argument("--injected-fault", action="store_true")
    args = cli.parse_args()
    archives = args.output.with_suffix(".stopped")
    archives.mkdir()
    report = {}
    reference = native_snapshot(args.input_workspace)
    failures = []
    with zipfile.ZipFile(args.archive) as raw:
        assert raw.testzip() is None
        for arm in ARMS:
            try:
                report[arm], native = arm_report(raw,arm,archives,args.native_base,
                    expected_pages=1 if args.check_first_page else 27,
                    expected_fault=args.check_first_page or args.injected_fault)
                assert native == reference
            except Exception:
                failures.append(arm)
                report[arm] = {"verification_error":traceback.format_exc(),
                               "captured_producer_evidence":partial_capture(raw,arm)}
    args.output.write_text(json.dumps(report,indent=2,sort_keys=True)+"\n")
    if failures:
        raise SystemExit("Independent verification failed for: " + ", ".join(failures))


if __name__=="__main__":
    main()
