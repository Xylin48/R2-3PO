"""Independently join forwarded SQLite VFS intervals with original scheduler clocks.
The native receipt/lineage reader remains separately required. No DB changes.
"""
import bisect
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import sys
import zipfile

ROLES=("other","episodic","knowledge","queue","workspace","native")
OPS=("invalid","open","close","read","write","sync","delete","truncate","lock","unlock","shm_lock")
OWNER={"r2_ci_prepared_write_source_proof","r2_ci_prepared_project_next_proof","r2_ci_prepared_ack_next_proof"}
COMMIT={"source_commit","publication_commit","ack_commit"}

def summarize(events):
    if not events:
        return dict(calls=0,wall_ns=0,cpu_ns=0,off_cpu_ns=0,max_wall_ns=0,rc={})
    wall=sum(e[1]-e[0] for e in events)
    cpu=sum(e[3]-e[2] for e in events)
    return dict(calls=len(events),wall_ns=wall,cpu_ns=cpu,off_cpu_ns=wall-cpu,
                max_wall_ns=max(e[1]-e[0] for e in events),rc=Counter(e[8] for e in events))

def analyze(log,trace):
    lanes=[tuple(map(int,line.split()[1:])) for line in log if line.startswith("G08_LANE ")]
    assert lanes and all(a[3]<=b[0] for a,b in zip(lanes,lanes[1:]))
    assert all(l[0]<=l[1]<=l[2]<=l[3] and l[4]<=l[5]<=l[6]<=l[7] for l in lanes)
    starts=[l[1] for l in lanes]
    # Independently reconstruct original nested owner scopes and verify sums.
    stack=[]
    roots=[]
    owners=[]
    commits=[]
    for line in log:
        if not line.startswith("G08_OWNER "):continue
        _,name,*fields=line.split()
        depth,sem,resume,receipt,at,wall,cpu,child_w,child_c=map(int,fields)
        children=[]
        while stack and stack[-1][0]>depth:children.append(stack.pop())
        children.reverse()
        assert all(x[0]==depth+1 and at<=x[1]<=x[2]<=at+wall for x in children)
        assert all(a[2]<=b[1] for a,b in zip(children,children[1:]))
        assert sum(x[2]-x[1] for x in children)==child_w and sum(x[3] for x in children)==child_c
        assert wall>=child_w and cpu>=child_c
        node=(depth,at,at+wall,cpu,name,sem)
        stack.append(node)
        if name in OWNER:owners.append(node)
        if name in COMMIT:commits.append(node)
        if depth==0:
            assert len(stack)==1
            roots.append(stack.pop())
    assert not stack
    owners.sort(key=lambda x:x[1])
    commits.sort(key=lambda x:x[1])
    # These separate durable owner operations and their commit calls
    # must not overlap on the native scheduler thread.
    assert all(a[2]<=b[1] for a,b in zip(owners,owners[1:]))
    assert all(a[2]<=b[1] for a,b in zip(commits,commits[1:]))
    owner_at=[x[1] for x in owners]
    commit_at=[x[1] for x in commits]
    def enclosing(entries,at,e):
        i=bisect.bisect_right(at,e[0])-1
        if i<0 or e[0]>=entries[i][2]:return None
        assert e[1]<=entries[i][2],(e,entries[i])
        return entries[i]
    magic,n,overflow=trace[0].split("\t")
    assert magic=="G08VFS1" and int(overflow)==0 and int(n)==len(trace)-1 and int(n)>0
    events=[tuple(map(int,line.split("\t"))) for line in trace[1:]]
    assert all(len(e)==9 and e[0]<=e[1] and e[2]<=e[3] and 0<=e[4]<len(ROLES)
               and 0<e[6]<len(OPS) for e in events)
    assert all(a[1]<=b[0] and a[3]<=b[2] for a,b in zip(events,events[1:]))
    by_role=defaultdict(list)
    by_lane=defaultdict(list)
    by_role_op=defaultdict(list)
    by_lane_role_op=defaultdict(list)
    by_commit=defaultdict(list)
    by_commit_op=defaultdict(list)
    outside_owners=defaultdict(list)
    tails=[]
    for e in events:
        i=bisect.bisect_right(starts,e[0])-1
        assert i>=0 and e[1]<=lanes[i][2],(e,lanes[i] if i>=0 else None)
        l=lanes[i]
        assert l[5]<=e[2]<=e[3]<=l[6]
        lane=f"{l[8]}/{l[9]}/{l[11]}"
        role,op=ROLES[e[4]],OPS[e[6]]
        owner=enclosing(owners,owner_at,e)
        commit=enclosing(commits,commit_at,e)
        by_role[role].append(e)
        by_lane[lane].append(e)
        by_role_op[(role,op)].append(e)
        by_lane_role_op[(lane,role,op)].append(e)
        if commit:
            assert owner and owner[1]<=commit[1]<=commit[2]<=owner[2]
            by_commit[commit[4]].append(e)
            by_commit_op[(commit[4],role,op)].append(e)
        if not owner:
            outside_owners[(lane,role,op)].append(e)
        if e[1]-e[0]>50_000_000:
            tails.append(dict(at_ns=e[0],wall_ns=e[1]-e[0],cpu_ns=e[3]-e[2],lane=lane,role=role,op=op,
                              flags=e[5],detail=e[7],rc=e[8],owner=owner[4] if owner else None,
                              commit=commit[4] if commit else None))
    def flat(mapping):
        return {"/".join(k) if isinstance(k,tuple) else k:summarize(v) for k,v in mapping.items()}
    dispatch=defaultdict(lambda:[0,0,0])
    for l in lanes:
        a=dispatch[f"{l[8]}/{l[9]}/{l[11]}"]
        a[0]+=1;a[1]+=l[2]-l[1];a[2]+=l[6]-l[5]
    scope=defaultdict(lambda:[0,0,0])
    for c in commits:
        a=scope[c[4]]
        a[0]+=1;a[1]+=c[2]-c[1];a[2]+=c[3]
    return dict(events=len(events),roots=len(roots),dispatch_count=len(lanes),by_role=flat(by_role),
                by_role_operation=flat(by_role_op),by_lane_operation=flat(by_lane_role_op),
                by_commit=flat(by_commit),by_commit_operation=flat(by_commit_op),
                outside_measured_transaction_owners=flat(outside_owners),
                dispatches={k:dict(calls=a[0],wall_ns=a[1],cpu_ns=a[2],
                                   off_cpu_ns=a[1]-a[2],vfs=summary,
                                   off_cpu_outside_measured_vfs_ns=a[1]-a[2]-summary["off_cpu_ns"])
                            for k,a in dispatch.items() for summary in [summarize(by_lane[k])]},
                commit_scopes={k:dict(calls=a[0],wall_ns=a[1],cpu_ns=a[2],off_cpu_ns=a[1]-a[2]) for k,a in scope.items()},
                tails_over_50ms=tails)

if __name__=="__main__":
    path=Path(sys.argv[1])
    sha=hashlib.sha256(path.read_bytes()).hexdigest()
    assert len(sys.argv)==3 and sha==sys.argv[2]
    with zipfile.ZipFile(path) as z:
        assert z.testzip() is None
        log=z.read("later-observed/native.log").decode().splitlines()
        trace=z.read("later-observed/dispatch-vfs.tsv").decode().splitlines()
        result=json.loads(z.read("later-observed/result.json"))
        assert hashlib.sha256(z.read("later-observed/r2-offline-conversation")).hexdigest()==result["binary_sha256"]
    assert result["exit"]==0
    assert not any(marker in line for line in log for marker in ("ERROR: AddressSanitizer","LeakSanitizer","runtime error:"))
    r=analyze(log,trace)
    r.update(archive_sha256=sha,binary_sha256=result["binary_sha256"],endpoint=result["endpoint"])
    print(json.dumps(r,indent=2,sort_keys=True))
