"""Reconcile original early second-pass offer clocks with native durable source slots."""
from collections import Counter
from contextlib import closing
import io
import json
from pathlib import Path
import sys
import tarfile
import zipfile

from auth_second import authenticate
from authentic_boundary import db_ro, encode
from r2_cognitive_host_review import verified_choices
from r2_cognitive_mixed_workload import progress


if __name__=="__main__":
    raw,output=(Path(arg).resolve() for arg in sys.argv[1:])
    work,initial=authenticate(raw,output/"restore")
    with zipfile.ZipFile(raw) as z,tarfile.open(fileobj=io.BytesIO(z.read(z.namelist()[0]))) as ar:
        root="run/deferred-review/four-file/"
        records=json.load(ar.extractfile(root+"model-transcript.json"))["records"]
    with closing(db_ro(work/"cognitive-workspace.db")) as db:
        (candidate,),=db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
        receipts=db.execute("SELECT receipt,ordinal,native_id,revision,slot FROM ci_extended_assessment "
                            "WHERE start_version=56 ORDER BY ordinal").fetchall()
    rows=[]
    selected=[row for row in verified_choices(records,candidate,initial["native_base"],defer=True)
              if row[2]["review_pass"]==2 and "extended_review" in row[3]]
    assert len(selected)==len(receipts)==6
    for (rid,ordinal,event,revision,slot),(record,request,stage,answer) in zip(receipts,selected,strict=True):
        assert ordinal==stage["visited_roots"]+1
        assert slot==answer["extended_review"]["slot"]
        assert [(row["native_event"],row["source_revision"]) for row in request["utterances"] if row["slot"]==slot]==[(event,revision)]
        rows.append(dict(receipt=rid,root=ordinal,native_event=event,revision=revision,slot=slot,
                         at_ns=record["request_elapsed_ns"],model=record["request"]["model"],
                         options=record["request"]["options"]))
    final_first=[row[0] for row in verified_choices(records,candidate,initial["native_base"],defer=True)
                 if row[2]["review_pass"]==1][-1]["request_elapsed_ns"]
    windows=[]
    for start,end in zip([final_first,*[r["at_ns"] for r in rows[:-1]]],[r["at_ns"] for r in rows],strict=True):
        counts=Counter(row["stage"] for row in records if start<row["request_elapsed_ns"]<end)
        windows.append(dict(start=start,end=end,gap_s=(end-start)/1e9,intervening=dict(counts)))
    cohort=progress(work,{},prepared_layout=True)
    result=dict(source=initial["original_source"],native_generation=initial["original_generation"],rows=rows,windows=windows,
                stopped_feed=cohort["feed"],stopped_job_states=cohort["job_states"])
    (output/"historical-six-root-timing.json").write_text(encode(result)+"\n")
    print(encode({k:v for k,v in result.items() if k!="rows"}))
