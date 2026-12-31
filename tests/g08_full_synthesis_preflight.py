"""Validate the new observer and independent reader against two pinned real archives."""
from contextlib import closing
import copy
import hashlib
import io
import json
from pathlib import Path
import sqlite3
import sys
import tarfile
import zipfile

from g08_boundary_observation import observe
from g08_full_synthesis_observer import validate_prefix
from g08_full_synthesis_readback import verify_pages, independent_boundary
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import verified_choices
from r2_cognitive_layout_fixture import projection_receipt

def unpack(path, root, case, outer, inner, revision):
    raw = path.read_bytes()
    assert hashlib.sha256(raw).hexdigest()==outer
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        assert z.testzip() is None and z.namelist()==["matched.tar.xz"]
        data=z.read("matched.tar.xz")
    assert hashlib.sha256(data).hexdigest()==inner
    prefix=f"matched/run/{case}/four-file"
    with tarfile.open(fileobj=io.BytesIO(data)) as t:
        assert t.extractfile("revision").read().strip().decode()==revision
        base=json.load(t.extractfile("matched/run/common-6/common.json"))["bootstrap"]["native_base"]
        t.extractall(root,members=[m for m in t.getmembers() if m.name.startswith(prefix+"/")],filter="data")
    return root/prefix,base

def main():
    original, donor, root=map(Path,sys.argv[1:])
    o,base=unpack(original,root/"reference","deferred-review",
        "3833a968673282eba3589cc588b3c5218c6e454684583ad9e331aa46533b133a",
        "aff79ac893c83559d35c6ca3efddd457f2900194991f9f2122d087e44d58cd6c",
        "46eae71a4760a7daeb4e247af809fb5140ec6532")
    d,donor_base=unpack(donor,root/"donor","full-review",
        "5f5c5f83ed9c03a71eb74b7926763199192b9e4be9d53f08f5ca71702174f769",
        "6f5de260c1e0f0e782e1df116fb5bbbf0195d7b2e8b139105f95d989344bfb87",
        "a72492f133f99255b5b9df787f64893957a266eb")
    assert base==donor_base==18
    # Recover only detached copies, if the original archive retains rollback journals.
    for trial in (o,d):
        for journal in (trial/"workspace").rglob("*.db-journal"):
            with closing(sqlite3.connect(journal.with_name(journal.name[:-8]))) as db:
                assert db.execute("PRAGMA quick_check").fetchall()==[("ok",)]
    initial=observe(o/"workspace")
    assert not initial["pages"] and not initial["audit_for_tail"] and not initial["decision"]
    cut=projection_receipt(o/"workspace",require_current=True,verify_current_rows=True)
    assert cut["head"]==9646
    sample=observe(d/"workspace",start=2)
    validate_prefix([tuple(p[:4]) for p in sample["pages"]])
    assert len(sample["pages"])==27 and sample["pages"][-1][2:4]==(52,53)
    assert len(sample["audit_for_tail"])==1 and not sample["decision"] and not sample["knowledge_result"]
    assert sample["workspace_verification"][0][1:]==(63,0)
    native=native_snapshot(d/"workspace")
    assert len(native[0])==4230
    with closing(sqlite3.connect((d/"workspace/cognitive-workspace.db").as_uri()+"?mode=ro",uri=True)) as db:
        candidate,=db.execute("SELECT candidate FROM ci_extended_session WHERE thread=1 AND start_version=2").fetchone()
        transcript=json.loads((d/"model-transcript.json").read_text())["records"]
        verified=list(verified_choices(transcript,candidate,base,defer=False))
        requests=[q for _,q,s,a in verified if "extended_synthesis" in a]
        proof=verify_pages(db,candidate,base,native[1],requests,start=2)
        assert proof["pages_at_stop"]==27 and proof["durable_pages"][-1][2:]==[52,53]
        bad=copy.deepcopy(requests)
        bad[-1]["extended_semantic_review"]["next_rationales"][0]["reasoning_receipt"]+=1
        try:
            verify_pages(db,candidate,base,native[1],bad,start=2)
        except AssertionError:
            pass
        else:
            raise AssertionError("reader accepted a changed final-page source receipt")
        broken=[tuple(p[:4]) for p in sample["pages"]]
        broken[-1]=broken[-1][:3]+(54,)
        try:
            validate_prefix(broken)
        except AssertionError:
            pass
        else:
            raise AssertionError("observer accepted an incorrect final page endpoint")
    # This file is fixture-test metadata, never a native trial or timing result.
    fixture_meta=root/"fixture-only"
    fixture_meta.mkdir()
    (fixture_meta/"boundary-stopped.json").write_text(json.dumps({"process_bound_s":600,"post_synthesis_bound_s":180,"live_samples":[],"fixture_only":True}))
    boundaries=independent_boundary(d/"workspace",proof,verified,fixture_meta)
    assert boundaries["audit_matching_tail"] and not boundaries["decisions"] and not boundaries["published"]
    print(json.dumps({"fixture_only":True,"original_projection":cut,"donor_chain":proof,
                      "donor_observation":sample,"independent_boundary":boundaries,
                      "mutations_rejected":2},indent=2))

if __name__=="__main__":
    main()
