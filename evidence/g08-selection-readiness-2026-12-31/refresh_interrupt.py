"""Check cold selection restart while preserving durable workspace verification."""
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import boundary, digest, encode
from native_predecision import capture, read_native_base
from summarize_refresh import read_events

root, archive, donor, source = (Path(p).resolve() for p in sys.argv[1:])
assert digest(archive)=="1ed90c74c338648fab32970e818e4c1b86bdc57a5b81916a092e9348120be40f"
with zipfile.ZipFile(archive) as z:
    assert z.testzip() is None
    members=[n for n in z.namelist() if n.startswith("native/workspace/")]
    z.extractall(root/"old",members)
entry=root/"old/native/workspace"
before=boundary(entry)
assert before["verify"]==[(73,0)] and before["projection"]["head"]==9570
assert before["projection"]["current_rows_verified"] and not before["decisions"]
assert not before["decisions"] and before["protected_sha256"]=="25203b1bef58bab3b0d4ac4962686d9742093060c7553aff210d7f632606061e"
base=read_native_base(donor)

first=root/"evidence/interrupt"
(first/"evidence").mkdir(parents=True)
capture(first,entry,source,base,entry_verified=73,entry_head=9570,stop_after_refresh=17)
interrupted=first/"evidence/native"
first_stop=json.loads((interrupted/"result.json").read_text())
trace=read_events(interrupted/"native.log")
assert first_stop["end_reason"]=="selected-source-prefix-visible" and first_stop["requests"]==0
assert 17<=trace["advances"]<trace["refresh"][-1][5]
assert not trace["first_ready_ns"]
mid=boundary(interrupted/"workspace")
assert mid["verify"]==[(73,0)] and mid["stage"]==before["stage"] and mid["protected_sha256"]==before["protected_sha256"]
assert not mid["decisions"]

restart=root/"evidence/restart"
(restart/"evidence").mkdir(parents=True)
capture(restart,interrupted/"workspace",source,base,entry_verified=73,entry_head=mid["projection"]["head"],allow_pending=True)
reopened=restart/"evidence/native"
after=json.loads((reopened/"result.json").read_text())
second_trace=read_events(reopened/"native.log")
assert second_trace["refresh"] and second_trace["refresh"][0][3]==0
assert after["before"]["verify"]==[[73,0]] and after["before"]["stage"]==first_stop["after"]["stage"]
assert after["after"]["stage"]==first_stop["after"]["stage"]
result={
    "interrupted":first_stop,"restart":after,
    "interrupted_refresh":trace,"restart_refresh":second_trace,
}
(root/"evidence"/"restart-cursor-readback.json").write_text(encode(result)+"\n")
print(encode({
    "interrupted":{"admitted":first_stop["admitted"], "cursor":trace["refresh"][-1][4],
    "total":trace["refresh"][-1][5],"verified":first_stop["after"]["verify"],"projection":mid["projection"]},
    "restart":{"admitted":after["admitted"],"first_cursor":second_trace["refresh"][0][3],
    "advances":second_trace["advances"],"verified":after["after"]["verify"],"end":after["end_reason"]},
}),flush=True)
