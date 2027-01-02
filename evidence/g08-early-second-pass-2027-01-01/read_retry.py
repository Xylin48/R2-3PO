"""Recheck the exact deferred-job publication and keep the foreign claim untouched."""
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import boundary, digest, encode
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_workload_progress import progress
from run_claim_restart import job_state
from verify_refresh_archive import extract, projection_suffix


if __name__=="__main__":
    raw,prior,out=(Path(arg).resolve() for arg in sys.argv[1:4])
    assert digest(raw)==sys.argv[4]
    assert digest(prior)=="1351d1eba5cb9f859fd8c847b5f8644c0ecda8b5c2fa345cc3189640451c0f4c"
    with zipfile.ZipFile(prior) as archive:
        assert archive.testzip() is None
        source=extract(archive,"workspace/",out/"prior")
    with zipfile.ZipFile(raw) as archive:
        assert archive.testzip() is None
        stopped=extract(archive,"workspace/",out/"latest")
        observed=json.loads(archive.read("retry-result.json"))
        samples=json.loads(archive.read("retry-live-samples.json"))
        log=archive.read("native.log").decode(errors="replace")
    assert observed["exit"]==0 and native_snapshot(source)==native_snapshot(stopped)
    assert all(marker not in log for marker in ("ERROR: AddressSanitizer","LeakSanitizer","runtime error:"))
    assert job_state(source,433)==(433,382,3,1,None,1)
    owned=job_state(stopped,433)
    assert list(owned)==observed["output_owned"]
    assert job_state(source,432)==job_state(stopped,432)==(432,381,2,1,None,1)
    def stages(work):
        return progress(work,{"owned":{382},"foreign":{381}},trace_cohorts=("owned","foreign"),
                        prepared_layout=True)["event_stages"]
    before,after=stages(source),stages(stopped)
    assert before[381]==after[381] and after[381]["acknowledged"] is False
    assert after[382]["revision"]==before[382]["revision"] and after[382]["digest"]==before[382]["digest"]
    first=next((t for t,row in samples if row[2]==5),None)
    if first is not None:
        assert owned[2]==5 and owned[3]>1 and after[382]["acknowledged"] and after[382]["published"]
    cut=boundary(stopped)["projection"]
    out_data=dict(endpoint=observed["endpoint"],input_claim=observed["input_owned"],stopped_claim=owned,
                  unchanged_foreign_claim=observed["foreign"],first_ack_ns=first,receipts=after,projection=cut,
                  projection_suffix=projection_suffix(stopped,boundary(source)["projection"],cut))
    (out/"independent-deferred-retry-readback.json").write_text(encode(out_data)+"\n")
    print(encode(out_data),flush=True)
