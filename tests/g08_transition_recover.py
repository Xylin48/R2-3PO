"""Read back the original deferred transition independently from stopped databases."""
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

def verify_page(db, candidate, base, generation, request):
    t, start = 1, 56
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
    assert pages
    prior_receipt=None
    synthesis_chain=seed
    next_from=0
    for rid,ver,first,last,previous,prior,before,after,chain,note in pages:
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
    assert [(x["native_event"],x["source_revision"],x["reasoning_receipt"])
            for x in request["extended_semantic_review"]["next_rationales"]]==[(a[6],a[8],a[2]) for a in rows[:2]]
    return {"pass_start":start, "verified_assessments":len(rows), "pages_at_stop":len(pages),
            "first_receipt":pages[0][0], "first_checkpoint":pages[0][1], "first_range":list(pages[0][2:4]),
            "assessment_tail":chains[-1].hex(), "first_synthesis_chain":pages[0][8].hex()}

def arm_report(archive, arm, root):
    prefix=arm+"/"
    status=archive.read(prefix+"exit-status").decode().strip()
    raw=archive.read(prefix+"stopped-trial.tar.gz")
    stopped_hash=sha(raw)
    assert stopped_hash==archive.read(prefix+"stopped-trial.sha256").decode().split()[0]
    with tarfile.open(fileobj=io.BytesIO(raw)) as stopped:
        stopped.extractall(root,filter="data")
    row={"exit_status":status,"stopped_archive_sha256":stopped_hash}
    trial=root/arm
    work=trial/"workspace"
    if status!="1":
        raise ValueError(f"expected the original reporting exit, got {status}")
    log=archive.read(prefix+"runner.log").decode()
    assert log.rstrip().endswith("KeyError: 'integrated_rationales'")
    stop=json.loads(archive.read(prefix+"stop-state.json"))
    assert stop["counts"]==[52,53] and stop["deferrals"]==1
    assert len(stop["pages"])==1 and stop["pages"][0][2:]==[0,2]
    binary=sha((trial/"r2-offline-conversation").read_bytes())
    assert binary==archive.read(prefix+"binary.sha256").decode().split()[0]
    with open_db(work/"cognitive-workspace.db") as db:
        ((candidate,),)=db.execute("SELECT candidate FROM ci_extended_session WHERE thread=1 AND start_version=56").fetchall()
    result={"native_base":int(sys.argv[4]),"candidate":candidate,"first_synthesis_visible_ns":stop["first_visible_ns"],
            "last_without_synthesis_sample_ns":stop["last_without_page_ns"],"synthesis_pages_at_stop":len(stop["pages"]),
            "terminal_counts":stop["counts"],"original_reporting_exception":"KeyError: integrated_rationales"}
    cut=projection_receipt(work,verify_current_rows=True)
    result["final_projection"]=cut
    databases=list(work.rglob("*.db"))
    for p in databases:
        with open_db(p) as db:
            assert db.execute("PRAGMA integrity_check").fetchall()==[("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
    assert len(databases)==9
    native=native_snapshot(work)
    assert len(native[0])==4230
    records=json.loads(archive.read(prefix+"model-transcript.json"))["records"]
    verified=list(verified_choices(records,result["candidate"],result["native_base"],defer=True))
    assessments=[(r,s) for r,_,s,a in verified if "extended_review" in a and s["review_pass"]==2]
    result["events"]=[s["next_native_event"] for _,s in assessments]
    assert result["events"]==list(range(65,72))
    result["request_elapsed_ns"]=[r["request_elapsed_ns"] for r,_ in assessments]
    assert result["request_elapsed_ns"]==sorted(set(result["request_elapsed_ns"]))
    first=[(r,q) for r,q,s,a in verified if "extended_synthesis" in a and s["review_pass"]==2 and s["integrated_rationales"]==0]
    [(offer,request)]=first
    result["first_synthesis_offer_ns"]=offer["request_elapsed_ns"]
    assert result["request_elapsed_ns"][-1]<=offer["request_elapsed_ns"]<=result["first_synthesis_visible_ns"]
    with open_db(work/"cognitive-workspace.db") as db:
        assert db.execute("SELECT count(*) FROM ci_extended_deferred_v1").fetchone()==(1,)
        page=verify_page(db,result["candidate"],result["native_base"],native[1],request)
        rows=db.execute("SELECT * FROM ci_extended_assessment ORDER BY thread,start_version,ordinal")
        encoded=[[x.hex() if isinstance(x,bytes) else x for x in row] for row in rows]
        assert len(encoded)==105
        result["assessment_rows_sha256"]=sha(json.dumps(encoded,separators=(",",":")).encode())
        durable=db.execute("SELECT receipt,version,from_count,through_count FROM ci_extended_synthesis WHERE thread=1 AND start_version=56").fetchall()
        assert [list(page) for page in durable]==stop["pages"]
        for (record,stage) in assessments:
            payload=json.loads(record["request"]["messages"][-1]["content"])
            slot=stage["assessment_slot"]
            match,=[u for u in payload["utterances"] if u["slot"]==slot]
            assert db.execute("SELECT revision,slot FROM ci_extended_assessment WHERE thread=1 AND start_version=56 AND native_id=?",
                              (match["native_event"],)).fetchall()==[(match["source_revision"],slot)]
    assert page["pages_at_stop"]==result["synthesis_pages_at_stop"]
    with open_db(work/"cognitive-prepared/knowledge.db") as db:
        sweep=db.execute("SELECT phase,total,visited,checked,current,current_text,hex(catalog_digest) "
                         "FROM ci_inventory_native_pass WHERE candidate=?", (result["candidate"],)).fetchall()
    lines=archive.read(prefix+"continued.log").decode(errors="replace").splitlines()
    row.update({"binary_sha256":binary,"integrity_fk_pairs":len(databases),"stopped_projection":cut,
                "native_sweep":sweep,"page":page,"result":result,
                "request_native_sweep":request.get("extended_inventory",{}).get("native_sweep_validated"),
                "effective_transport_sha256":sha(canonical([{k:v for k,v in r.items() if k!="request_elapsed_ns"}
                                                           for r in records])),
                "scheduler":[x for x in lines if "[R2 Prepared Scheduler]" in x or "[R2 Scheduler Probes]" in x]})
    return row,native

def main():
    raw,root,out=map(Path,sys.argv[1:4])
    report={}
    reference=native_snapshot(root/"matched/run/deferred-review/four-file/workspace")
    with zipfile.ZipFile(raw) as z:
        assert z.testzip() is None
        for arm in ARMS:
            try:
                row,native=arm_report(z,arm,root)
                if native is not None:
                    assert reference is None or native==reference
                    reference=native
                report[arm]=row
            except Exception:
                report[arm]={"verification_error":traceback.format_exc()}
    out.write_text(json.dumps(report,indent=2,sort_keys=True)+"\n")
    print(json.dumps(report,sort_keys=True))

if __name__=="__main__":
    main()
