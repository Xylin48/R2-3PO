"""Recover committed evidence independently even when the producer's formatter fails.

Run against a downloaded raw producer ZIP and the original input ZIP. The
original host fixture modules must be supplied from revision 46eae71a...
No rerun, native action, model call, or qualification credit is performed.
"""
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

from g08_boundary_wire_proof import digest
from g08_boundary_publication_proof import verify as boundary_proof

ARMS=("control-1","candidate-1","candidate-2","control-2")
ORIGINAL="3833a968673282eba3589cc588b3c5218c6e454684583ad9e331aa46533b133a"
INNER="aff79ac893c83559d35c6ca3efddd457f2900194991f9f2122d087e44d58cd6c"
ASSESS="The original reported preference supports this scope."


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def ro(path):
    return closing(sqlite3.connect(path.resolve().as_uri()+"?mode=ro",uri=True))


def recover_journals(workspace):
    for journal in workspace.rglob("*.db-journal"):
        with closing(sqlite3.connect(journal.with_name(journal.name[:-8]))) as db:
            assert db.execute("PRAGMA quick_check").fetchall()==[("ok",)]


def unpack_reference(path,root):
    raw=path.read_bytes()
    assert sha(raw)==ORIGINAL
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        assert z.testzip() is None and z.namelist()==["matched.tar.xz"]
        data=z.read("matched.tar.xz")
    assert sha(data)==INNER
    prefix="matched/run/deferred-review/four-file/workspace"
    with tarfile.open(fileobj=io.BytesIO(data)) as t:
        assert t.extractfile("revision").read().strip()==b"46eae71a4760a7daeb4e247af809fb5140ec6532"
        base=json.load(t.extractfile("matched/run/common-6/common.json"))["bootstrap"]["native_base"]
        t.extractall(root,members=[m for m in t.getmembers() if m.name.startswith(prefix+"/")],filter="data")
    work=root/prefix
    recover_journals(work)
    return work,base


def assessment_rows(db):
    return db.execute("SELECT ordinal,ref,receipt,version,slot,generation,native_id,observation,revision,digest,kind,note,prior,chain "
                      "FROM ci_extended_assessment WHERE thread=1 AND start_version=56 ORDER BY ordinal").fetchall()


def committed_assessments(db, reference, generation, base, verified):
    session=db.execute("SELECT candidate,epoch,total,target,journal,review,inventory,seed FROM ci_extended_session WHERE thread=1 AND start_version=56").fetchone()
    assert session==reference.execute("SELECT candidate,epoch,total,target,journal,review,inventory,seed FROM ci_extended_session WHERE thread=1 AND start_version=56").fetchone()
    c,epoch,total,target,journal,review,inventory,seed=session
    assert total==53 and seed==digest(b"R2-CI-extended-semantic-session-v1",1,56,c,epoch,total,target,journal,review,inventory)
    for table,where in (("ci_extended_assessment","WHERE thread=1 AND start_version=2"),
                        ("ci_extended_deferred_v1",""),("ci_extended_deferral_seal_v1",""),("ci_extended_retry_v1","")):
        assert db.execute("SELECT * FROM "+table+" "+where+" ORDER BY 1,2" if table!="ci_extended_deferral_seal_v1" else "SELECT * FROM "+table+" ORDER BY 1").fetchall()==reference.execute("SELECT * FROM "+table+" "+where+" ORDER BY 1,2" if table!="ci_extended_deferral_seal_v1" else "SELECT * FROM "+table+" ORDER BY 1").fetchall(),table
    rows=assessment_rows(db)
    original=assessment_rows(reference)
    assert len(original)==46 and 46<=len(rows)<=53 and rows[:46]==original
    previous=(0,0,0)
    chain=seed
    new_receipts=[]
    for i,row in enumerate(rows,1):
        ordinal,ref,rid,version,slot,gen,native,observation,revision,dg,kind,note,prior,current=row
        assert (ordinal,native,gen,kind,note)==(i,base+i,generation,1,ASSESS)
        assert all(a>b for a,b in zip((ref,rid,version),previous)) and 1<=slot<=3 and observation>=revision>0
        assert prior==chain and current==digest(b"R2-CI-extended-assessment-v1",seed,prior,ordinal,ref,rid,version,slot,gen,native,observation,revision,dg,kind,note.encode())
        assert db.execute("SELECT candidate,target,journal,digest FROM ci_concept_checkpoint WHERE thread=1 AND version=?",(version,)).fetchall()==[(c,target,journal,review)]
        assert db.execute("SELECT thread,version,polarity,status,wait,note FROM ci_concept_reasoning WHERE id=?",(rid,)).fetchall()==[(1,version,0,0,0,"Read this root.")]
        assert db.execute("SELECT generation,native_id,observation,revision,digest FROM ci_concept_reasoning_source WHERE receipt=? AND slot=?",(rid,slot)).fetchall()==[(gen,native,observation,revision,dg)]
        if i>46:
            matches=[]
            for record,q,s,a in verified:
                if "extended_review" not in a or s["review_pass"]!=2 or s["next_native_event"]!=native or s["assessment_slot"]!=slot: continue
                if any(u.get("slot")==slot and u.get("native_event")==native and u.get("source_revision")==revision for u in q["utterances"]):
                    matches.append(record["request_elapsed_ns"])
            assert matches, (i,rid)
            new_receipts.append({"ordinal":i,"receipt":rid,"possible_offer_ns":matches})
        previous=(ref,rid,version)
        chain=current
    return rows,{"first_pass_unchanged":True,"retained_prefix":46,"verified_second_pass":len(rows),
                 "new_receipts":new_receipts,"assessment_tail":chain.hex()}


def match_pages(db, rows, verified, visibility):
    pages=db.execute("SELECT receipt,version,from_count,through_count FROM ci_extended_synthesis WHERE thread=1 AND start_version=56 ORDER BY through_count").fetchall()
    if not pages:
        return pages,[],[]
    assert len(rows)==53 and len(pages)<=27
    assert [p[2:] for p in pages]==[(i,min(i+2,53)) for i in range(0,2*len(pages),2)]
    requests=[]
    timings=[]
    for p in pages:
        sources=[(a[6],a[8],a[2]) for a in rows[p[2]:p[3]]]
        matching=[]
        for record,q,s,a in verified:
            if "extended_synthesis" not in a or s["review_pass"]!=2 or s["integrated_rationales"]!=p[2]: continue
            if [(v["native_event"],v["source_revision"],v["reasoning_receipt"]) for v in s["next_rationales"]]==sources:
                matching.append((record,q))
        assert matching,p
        requests.append(matching[0][1])
        stamps=[r["request_elapsed_ns"] for r,_ in matching]
        samples=[v for v in visibility if tuple(v["page"])==p]
        assert len(samples)<=1
        seen=samples[0]["visible_ns"] if samples else None
        eligible=[stamp for stamp in stamps if seen is None or stamp<=seen]
        assert eligible,p
        timings.append({"page":list(p),"possible_offer_ns":eligible,"visibility_ns":seen,
                        "previous_sample_start_ns":samples[0].get("previous_sample_start_ns") if samples else None,
                        "unique_observed_timing":len(eligible)==1 and seen is not None})
    assert all(tuple(v["page"]) in pages for v in visibility)
    return pages,requests,timings


def arm(archive,label,root,reference,base):
    # Import the exact original read-only helper and the already-pinned page proof.
    from r2_cognitive_compatibility import native_snapshot
    from r2_cognitive_host_review import verified_choices
    from r2_cognitive_layout_fixture import projection_receipt
    from g08_full_synthesis_readback import verify_pages
    prefix=label+"/"
    result={}
    for file in ("exit-status","binary.sha256","stopped-trial.sha256","runner.log"):
        if prefix+file in archive.namelist():
            value=archive.read(prefix+file).decode(errors="replace")
            result[file]=value.strip() if file!="runner.log" else value[-2000:]
    raw=archive.read(prefix+"stopped-trial.tar.gz")
    assert sha(raw)==result["stopped-trial.sha256"].split()[0]
    with tarfile.open(fileobj=io.BytesIO(raw)) as t:
        t.extractall(root,filter="data")
    trial=root/label;work=trial/"workspace"
    recover_journals(work)
    binary=sha((trial/"r2-offline-conversation").read_bytes())
    assert binary==result["binary.sha256"].split()[0]
    result["binary_sha256"]=binary
    dbs=list(work.rglob("*.db"));assert len(dbs)==9
    for p in dbs:
        with ro(p) as db:
            assert db.execute("PRAGMA integrity_check").fetchall()==[("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
    result["integrity_fk_pairs"]=len(dbs)
    native=native_snapshot(work)
    assert native==native_snapshot(reference) and len(native[0])==4230
    result["native_rows"]=len(native[0])
    result["projection"]=projection_receipt(work,require_current=False,verify_current_rows=True)
    transcript=(trial/"model-transcript.json").read_bytes()
    if prefix+"model-transcript.json" in archive.namelist(): assert transcript==archive.read(prefix+"model-transcript.json")
    result["transcript_sha256"]=sha(transcript)
    records=json.loads(transcript)["records"]
    visibility=[json.loads(line) for line in (trial/"visibility.jsonl").read_text().splitlines()] if (trial/"visibility.jsonl").exists() else []
    stop=json.loads((trial/"stop-state.json").read_text()) if (trial/"stop-state.json").exists() else None
    result["producer_stop_state"]=stop
    result["native_exit_status"]=stop.get("native_exit_status") if stop else None
    with ro(work/"cognitive-workspace.db") as db,ro(reference/"cognitive-workspace.db") as initial:
        candidate,=db.execute("SELECT candidate FROM ci_extended_session WHERE thread=1 AND start_version=56").fetchone()
        verified=list(verified_choices(records,candidate,base,defer=True))
        rows,result["assessment"]=committed_assessments(db,initial,native[1],base,verified)
        pages,requests,timings=match_pages(db,rows,verified,visibility)
        result["committed_pages"]=len(pages)
        result["page_proof"]=verify_pages(db,candidate,base,native[1],requests) if pages else None
        result["page_timings"]=timings
        if stop is not None:
            assert [list(p) for p in pages]==stop["pages"] and stop["counts"]==[52,len(rows)]
    result["boundary"]=boundary_proof(work)
    result["boundary_live_samples"]=[json.loads(line) for line in (trial/"boundary.jsonl").read_text().splitlines()] if (trial/"boundary.jsonl").exists() else []
    log=(trial/"continued.log").read_text(errors="replace")
    result["native_sanitizer_markers"]=[v for v in ("ERROR: AddressSanitizer","LeakSanitizer","runtime error:") if v in log]
    result["full_synthesis_proven"]=len(pages)==27
    result["timing_comparable"]=len(pages)==27 and all(t["unique_observed_timing"] for t in timings) and result["native_exit_status"]==0 and not result["native_sanitizer_markers"]
    result["qualification_credit"]=0
    return result


def main():
    archive_path,original,output=map(Path,sys.argv[1:])
    root=output.with_suffix(".recovered");root.mkdir()
    reference,base=unpack_reference(original,root/"reference")
    report={"archive_sha256":sha(archive_path.read_bytes()),"original_sha256":ORIGINAL,"qualification_credit":0,"arms":{}}
    with zipfile.ZipFile(archive_path) as archive:
        assert archive.testzip() is None
        for label in ARMS:
            try:
                report["arms"][label]=arm(archive,label,root,reference,base)
            except Exception:
                report["arms"][label]={"verification_error":traceback.format_exc(),"raw_members":[n for n in archive.namelist() if n.startswith(label+"/")],"qualification_credit":0}
    output.write_text(json.dumps(report,indent=2,sort_keys=True)+"\n")
    if any("verification_error" in a for a in report["arms"].values()): raise SystemExit("At least one arm needs independent reconciliation")

if __name__=="__main__":
    main()
