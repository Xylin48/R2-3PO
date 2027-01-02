"""Bind the optional lane's consumed return to the original native outcome tag."""
from collections import Counter
import json
from pathlib import Path
import sys
import zipfile

from authentic_boundary import digest, encode
from read_choice import parse
from summarize_refresh import payloads

raw,out=(Path(s).resolve() for s in sys.argv[1:3])
assert digest(raw)==sys.argv[3]
with zipfile.ZipFile(raw) as archive:
    assert archive.testzip() is None
    lines=archive.read("native.log").decode(errors="replace").splitlines()
ticks=parse(lines)
paths=[]
for row in payloads(lines,"G08_FORM_PATH"):
    at,label,*detail=row
    paths.append((int(at),label,*map(int,detail)))
ready=[]
for i,t in enumerate(ticks):
    if t["ready"] and t["due"]:
        following=ticks[i+1]["clock"] if i+1<len(ticks) else float("inf")
        matching=[p[1:] for p in paths if t["clock"]<=p[0]<following]
        ready.append(dict(thread=t["thread"],version=t["version"],consumed=t["used"],
                          native_lane=t["chosen"],formation_requests=len(t["formation"]),
                          formation_return=matching,reasoning_statuses=[r for _,r in t["status_events"]]))
out.write_text(encode(dict(ready_and_due=ready,actual_formation_paths=Counter(p[1] for p in paths)))+"\n")
print(out.read_text())
