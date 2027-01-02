"""Read-only lifecycle check of the retained original-dispatch VFS capture."""
import bisect
import collections
import hashlib
import json
import sys
import zipfile
from pathlib import Path

archive = Path(sys.argv[1])
assert hashlib.sha256(archive.read_bytes()).hexdigest() == "06b5858ef18bee58a717916e3cd60d03977674ecba0c3d192fe5585ffaa73866"
with zipfile.ZipFile(archive) as z:
    assert z.testzip() is None
    lines = z.read("later-observed/dispatch-vfs.tsv").decode().splitlines()
    log = z.read("later-observed/native.log").decode().splitlines()
    result = json.loads(z.read("later-observed/result.json"))
    assert result["exit"] == 0
    assert hashlib.sha256(z.read("later-observed/r2-offline-conversation")).hexdigest() == result["binary_sha256"]
magic, count, overflow = lines[0].split("\t")
assert magic == "G08VFS1" and int(count) == len(lines)-1 == 90893 and overflow == "0"
events = [tuple(map(int, line.split("\t"))) for line in lines[1:]]
assert all(a[1] <= b[0] and a[3] <= b[2] for a,b in zip(events,events[1:]))
lanes = [tuple(map(int,line.split()[1:])) for line in log if line.startswith("G08_LANE ")]
assert len(lanes) == 676
lane_starts = [l[1] for l in lanes]
commits = []
for line in log:
    if line.startswith("G08_OWNER "):
        _,name,*values = line.split()
        if name in {"source_commit","publication_commit","ack_commit"}:
            d,sem,resume,receipt,at,wall,cpu,cw,cc = map(int,values)
            commits.append((at,at+wall,name))
commits.sort()
commit_starts = [c[0] for c in commits]
assert all(a[1] <= b[0] for a,b in zip(commits,commits[1:]))
roles = ("other","episodic","knowledge","queue","workspace","native")
active = {}
cycles = []
short_reads = 0
for e in events:
    at,end,cpu0,cpu1,role,flags,op,detail,rc = e
    i = bisect.bisect_right(lane_starts,at)-1
    assert i >= 0 and end <= lanes[i][2]
    l = lanes[i]
    assert l[5] <= cpu0 <= cpu1 <= l[6]
    assert rc in (0,522)
    if op == 1 and flags == 0x806:
        assert rc == 0 and role not in active
        active[role] = dict(lane=i, role=roles[role], opened=at, close=False, sync=[], short=0)
    if role in active:
        a = active[role]
        assert a["lane"] == i
        if rc == 522:
            assert op == 3 and flags == 0x806 and detail == 8
            a["short"] += 1
            short_reads += 1
        if op == 5:
            assert rc == 0 and detail == 2
            a["sync"].append(e)
        if op == 2 and flags == 0x806:
            assert rc == 0 and not a["close"]
            a["close"] = True
        if op == 6:
            assert rc == 0 and a["close"]
            sync = a["sync"]
            assert [x[5] for x in sync] in ([],[0x806,0x806,0x1000102])
            assert a["short"] == bool(sync)
            matched = []
            for x in sync:
                j = bisect.bisect_right(commit_starts,x[0])-1
                if j >= 0 and x[0] < commits[j][1]:
                    assert x[1] <= commits[j][1]
                    matched.append(commits[j])
            assert not matched or len(matched) == 3 and len(set(matched)) == 1
            a["commit"] = matched[0][2] if matched else None
            a["kind"] = "three-sync" if sync else "no-sync"
            if not sync:
                assert role == 2
            a["lane"] = f"{l[8]}/{l[9]}/{l[11]}"
            cycles.append(a)
            del active[role]
    else:
        assert rc != 522 and op != 5
        assert not (op == 2 and flags == 0x806) and op != 6
assert not active
assert len(cycles) == 1525 and short_reads == 1207
assert sum(len(c["sync"]) for c in cycles) == 3621
by_role = collections.Counter((c["role"],c["kind"]) for c in cycles)
by_lane = collections.Counter((c["lane"],c["role"],c["kind"]) for c in cycles)
by_commit = collections.Counter(c["commit"] for c in cycles if c["commit"])
assert by_commit == {"source_commit":370,"publication_commit":272,"ack_commit":318}
assert by_role == {("episodic","three-sync"):688,("knowledge","three-sync"):306,
                   ("knowledge","no-sync"):318,("queue","three-sync"):156,("workspace","three-sync"):57}
print(json.dumps({"cycles":len(cycles),"short_reads":short_reads,
    "by_role":{"/".join(k):v for k,v in sorted(by_role.items())},
    "by_lane":{"/".join(k):v for k,v in sorted(by_lane.items())},
    "by_commit":dict(by_commit)},indent=2))
