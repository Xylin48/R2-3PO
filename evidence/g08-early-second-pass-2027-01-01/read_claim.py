"""Independently authenticate the genuine interruption and the two separate claim outcomes."""
from contextlib import closing
import json
from pathlib import Path
import re
import sys
import zipfile

from auth_second import authenticate
from authentic_boundary import boundary, db_ro, digest, encode
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_workload_progress import progress
from verify_refresh_archive import extract, projection_suffix


if __name__=="__main__":
    raw,original,out=(Path(p).resolve() for p in sys.argv[1:])
    assert digest(raw)=="1351d1eba5cb9f859fd8c847b5f8644c0ecda8b5c2fa345cc3189640451c0f4c"
    donor,info=authenticate(original,out/"donor")
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        work=extract(archive,"workspace/",out/"stopped")
        result=json.loads(archive.read("claim-result.json"))
        crash=archive.read("interrupted.log").decode(errors="replace")
        restart=archive.read("restart.log").decode(errors="replace")
        observation=json.loads(archive.read("claim-samples.json"))
    cut,attempt=(int(v) for v in re.search(r"G08_CLAIM_CUT (\d+) (\d+)",crash).groups())
    assert cut==433 and attempt==1 and result["interrupted_exit"]==-9 and result["restart_exit"]==0
    states=[list(map(int,x)) for x in re.findall(r"G08_CLAIM_PROOF (\d+) (\d+) ([01])",restart)]
    assert states==result["proof_events"]==[[432,1,0],[433,1,1]]
    assert result["interrupted_job"]==[433,382,2,1,None,1]
    with closing(db_ro(donor/"cognitive-queue.db")) as original_q, closing(db_ro(work/"cognitive-queue.db")) as q:
        sql="SELECT id,native_id,state,attempt,episode FROM ci_job WHERE id IN (432,433) ORDER BY id"
        assert original_q.execute(sql).fetchall()==[(432,381,2,1,None),(433,382,1,0,None)]
        assert q.execute(sql).fetchall()==[(432,381,2,1,None),(433,382,3,1,None)]
    assert native_snapshot(work)==native_snapshot(donor)
    assert not any(x in restart for x in ("ERROR: AddressSanitizer","LeakSanitizer","runtime error:"))
    start=dict(info["state"]["projection"],head=7590)
    end=boundary(work)["projection"]
    first_release=next((stamp for stamp,_,job in observation if job[2]==3),None)
    status=progress(work,{"owned":{382},"foreign":{381}},trace_cohorts=("owned","foreign"),prepared_layout=True)
    assert status["event_stages"][382]["acknowledged"] is False and status["event_stages"][381]["acknowledged"] is False
    record=dict(target_projection=end,projection_suffix=projection_suffix(work,start,end),
                original_foreign_claim=states[0],same_directory_interrupted_claim=states[1],first_release_ns=first_release,
                owned_after=result["reopened_job"],receipts=status["event_stages"])
    (out/"claim-independent-readback.json").write_text(encode(record)+"\n")
    print(encode(record))
