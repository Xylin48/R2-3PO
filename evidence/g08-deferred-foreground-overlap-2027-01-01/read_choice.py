"""Read back actual serialized lane choices without counting readiness as an admitted request."""
from collections import Counter
from contextlib import closing
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import verified_choices
from verify_refresh_archive import extract, projection_suffix


def selected_ready(thread, status, position, total):
    return thread>0 and status==1 and position==total


def parse(lines):
    ticks=[]
    for line in lines:
        if "G08_ARB_" not in line:
            continue
        tag,*wire=line[line.index("G08_ARB_"):].split()
        clock,*args=map(int,wire)
        if tag=="G08_ARB_BEGIN":
            if ticks:
                assert ticks[-1]["completed"]
            first,due,thread,version,status,pos,total=args
            ticks.append(dict(clock=clock,first=first,due=due,thread=thread,version=version,
                              ready=selected_ready(thread,status,pos,total),completed=False,
                              status_events=[],formation=[]))
            continue
        entry=ticks[-1]
        assert clock>=entry["clock"] and not entry["completed"]
        if tag=="G08_ARB_FIRST":
            first,used=args
            assert first==entry["first"]
            entry["first_used"]=used
        elif tag=="G08_ARB_USED":
            last,used=args
            assert "first_used" in entry
            assert last==(entry["first"] if entry["first_used"] else 1-entry["first"]) or not used
            entry["chosen"],entry["used"],entry["completed"]=last,used,True
        elif tag=="G08_ARB_REASON_RESULT":
            entry["status_events"].append((clock,*args))
        elif tag=="G08_ARB_FORM":
            thread,version,status,pos,total,preferred,offer=args
            assert entry["due"] and preferred==entry["first"]
            entry["formation"].append(dict(clock=clock,offer=offer,thread=thread,version=version,
                 selected_ready=selected_ready(thread,status,pos,total),fallback="first_used" in entry))
        elif tag=="G08_ARB_FORM_RESULT":
            offer,status=args
            (admission,)=entry["formation"]
            assert offer==admission["offer"]
            admission["result"]=status
    assert ticks and ticks[-1]["completed"]
    return ticks


if __name__=="__main__":
    raw,previous,out=(Path(arg).resolve() for arg in sys.argv[1:4])
    assert digest(raw)==sys.argv[4]
    donor=digest(previous)
    boundaries={
        "dcd1a88a5bb4c29b307c4b42de7b99091be57addf805b416617039db5284c175":
            ("workspace/","workspace/"),
        "300c2018441d32a6916e6904f6971c3b97b939e9d9c256fb3b614746a5915ada":
            ("evidence/original/workspace/","evidence/common-deferral/workspace/"),
    }
    prefix, suffix_prefix = boundaries[donor]
    with zipfile.ZipFile(previous) as archive:
        assert archive.testzip() is None
        before_work=extract(archive,prefix,out/"previous")
        canonical_entry=before_work if prefix==suffix_prefix else extract(archive,suffix_prefix,out/"entry")
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        work=extract(archive,"workspace/",out/"measured")
        log=archive.read("native.log").decode(errors="replace").splitlines()
        recorded=json.loads(archive.read("choice-result.json"))
        records=json.loads(archive.read("model-transcript.json"))["records"]
    before,after=boundary(before_work),boundary(work)
    assert json.loads(encode(before))==recorded["initial"]
    assert json.loads(encode(after))==recorded["final"] and native_snapshot(before_work)==native_snapshot(work)
    assert recorded["exit"]==0 and not any(term in line for line in log for term in (
        "ERROR: AddressSanitizer","LeakSanitizer","runtime error:"))
    ticks=parse(log)
    formation=[(tick,native) for tick in ticks for native in tick["formation"]]
    offered=[row for row in records if row["stage"]=="formation"]
    assert len(formation)==len(offered)
    epoch=recorded["observer_started_ns"]
    assert all(native["clock"]<=epoch+row["request_elapsed_ns"] for (_,native),row in zip(formation,offered,strict=True))
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        prior_count=before["counts"][0][1]
        (candidate,),=db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
        linked=db.execute("SELECT receipt,native_id,revision,slot FROM ci_extended_assessment WHERE ordinal>? ORDER BY receipt",
                          (prior_count,)).fetchall()
    reasoning=list(verified_choices(records,candidate,18,defer=True))
    assert len(linked)<=len(reasoning)==recorded["original_choices"]
    for (_,event,revision,slot),(_,request,_,answer) in zip(linked,reasoning):
        assert slot==answer["extended_review"]["slot"]
        assert [(r["native_event"],r["source_revision"]) for r in request["utterances"] if r["slot"]==slot]==[(event,revision)]
    observations=Counter((int(tick["ready"]),int(admission["selected_ready"]),int(admission["fallback"])) for tick,admission in formation)
    proof=dict(ticks=len(ticks),eligible_at_entry=sum(bool(tick["ready"] and tick["due"]) for tick in ticks),
        formation_states=[[a,b,c,n] for (a,b,c),n in sorted(observations.items())],
        formation_offer_ids=Counter(str(a["offer"]) for _,a in formation),
        formation_dispositions=Counter(str(a.get("result","none")) for _,a in formation),
        formed_while_ready=[a for _,a in formation if a["selected_ready"]],
        reasoning_transport=len(reasoning),review_receipts=linked,endpoint=recorded["endpoint"],
        native_projection=after["projection"],projection_lineage=projection_suffix(work,boundary(canonical_entry)["projection"],after["projection"]))
    (out/"independent-option-arbitration-readback.json").write_text(encode(proof)+"\n")
    print(encode(proof))
