"""Audit the original archived controls, not an alternative G11 comparison."""
from collections import Counter, defaultdict
from hashlib import file_digest, sha256
import json
from pathlib import Path
import sys
import tarfile
import zipfile
archive=Path(sys.argv[1])
with archive.open('rb') as f:
    digest=file_digest(f,'sha256').hexdigest()
assert digest=='7bbdbbf82e626b839f88422dc734a16b0c2a59df0d8c2832fd8d10ac6026bd42'
assert archive.stat().st_size==42097314
counts=Counter(); groups=defaultdict(list); members=[]; exceptions=[]
with zipfile.ZipFile(archive) as z:
    assert z.testzip() is None and z.namelist()==['phase-g-cross.tar.xz']
    with z.open(z.namelist()[0]) as f,tarfile.open(fileobj=f,mode='r|xz') as t:
        for m in t:
            if not m.name.endswith('/model-transcript.json'): continue
            assert m.isfile()
            parts=m.name.split('/')
            assert len(parts)==7 and parts[0:3]==['.','run','run'] and parts[4] in ('baseline','candidate')
            raw=t.extractfile(m).read()
            members.append({'path':m.name,'sha256':sha256(raw).hexdigest()})
            fg=[x for x in json.loads(raw)['records'] if x['stage']=='foreground_answer']
            assert len(fg)==35
            for i,r in enumerate(fg):
                rq=r['request'];opt=rq['options'];ctx=opt['num_ctx'];actual=opt['num_predict']
                assert ctx==8192 and 64<=actual<=1024
                size=sum(len(x['content'].encode('utf-8')) for x in rq['messages'])
                # The wire request has already joined system sections. The original
                # allocator may have considered input that was not serialized.
                fit=min(1024,ctx-512-(size*10+31)//32)
                source=parts[4];counts[(source,'requests')]+=1
                counts[(source,'exact_wire_fit' if actual==fit else 'wire_fit_difference')]+=1
                if actual<1024:
                    counts[(source,'reduced')]+=1
                    if actual==fit: counts[(source,'reduced_exact_wire_fit')]+=1
                    groups[(source,i)].append((size,actual,fit))
                if actual!=fit:
                    assert i==33 and r['phase']=='restart_process' and actual<fit
                    exceptions.append({'path':m.name,'foreground_ordinal_zero_based':i,'transport_ordinal':r['ordinal'],'phase':r['phase'],'wire_utf8_bytes':size,'actual':actual,'wire_fit':fit,'difference':fit-actual})
assert len(members)==40 and len(exceptions)==40
assert counts[('baseline','requests')]==420 and counts[('candidate','requests')]==980
out={'scope':'Original recorded controls and wire-byte allocation audit only; not tokenization, causal proof of earlier allocation, a supplemental matched comparison, or new acceptance.', 'archive_sha256':digest,'source':{'baseline':'d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc','candidate':'957f9265eea609ed31e85db90c40c09966a9161e'},'formula':'min(1024,8192-512-ceil(UTF8 message content bytes*10/32))','counts':{s:{k:v for (source,k),v in sorted(counts.items()) if source==s} for s in ('baseline','candidate')},'reduced_by_position':[{'source':s,'foreground_ordinal_zero_based':i,'count':len(v),'wire_bytes_min':min(x[0] for x in v),'wire_bytes_max':max(x[0] for x in v),'actual':sorted({x[1] for x in v}),'wire_fit':sorted({x[2] for x in v})} for (s,i),v in sorted(groups.items())], 'exceptions':sorted(exceptions,key=lambda x:x['path']),'transcripts':sorted(members,key=lambda x:x['path'])}
print(json.dumps(out,sort_keys=True,indent=2))
