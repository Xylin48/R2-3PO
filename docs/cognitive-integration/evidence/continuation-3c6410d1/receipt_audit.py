import hashlib, json, tarfile, zipfile, collections, sys
from pathlib import Path
p=Path(sys.argv[1]); sha=lambda b: hashlib.sha256(b).hexdigest()
files={}; report=None; exit_status=None
with zipfile.ZipFile(p) as z:
    assert z.testzip() is None
    assert z.namelist()==['phase-g-cross.tar.xz']
    with tarfile.open(fileobj=z.open(z.namelist()[0]),mode='r|xz') as t:
        for m in t:
            if not m.isfile(): continue
            n=m.name.rsplit('/',1)[-1]
            if n in ('model-transcript.json','initial-cache.json','restart-cache.json','r2-offline-conversation','workload-progress.json','exit-status'):
                b=t.extractfile(m).read()
                if n=='workload-progress.json': report=json.loads(b); report_hash=sha(b)
                elif n=='exit-status': exit_status=int(b)
                else: files[m.name]=(sha(b),json.loads(b) if n.endswith('.json') else None)
assert len(report['planned'])==len(report['results'])==40
rows=[]
for r in report['results']:
    prefix=f"./run/run/{r['trial']}/{r['source']}/{r['physical_layout']}-{'poll' if r['drain_observer']=='none' else r['drain_observer']}-{r['cache_state']}/"
    checks={}; row={'path':prefix,'revision':r['source_revision'],'source':r['source'],'layout':r['physical_layout'],'cache':r['cache_state'],'checks':checks}
    th, transcript=files[prefix+'model-transcript.json']; bh,_=files[prefix+'r2-offline-conversation']
    checks['transcript_hash']=th==r['model_observation']['sha256']; checks['binary_hash']=bh==r['binary_sha256']; checks['transcript_count']=len(transcript['records'])==r['model_observation']['requests']; checks['source_revision']=r['source_revision']==report['revisions'][r['source']]
    row.update(transcript_sha256=th,binary_sha256=bh,requests=len(transcript['records']))
    for phase,receipt,storage in [('initial',r['cache_start'],r['initial_storage']),('restart',r['restart']['cache_start'],r['restart']['previous_closed_storage'])]:
        h,c=files[prefix+phase+'-cache.json']; row[phase+'_cache_sha256']=h
        checks[phase+'_receipt_exact']=c==receipt
        checks[phase+'_scope']=c['storage_scope_sha256']==storage['storage_scope_sha256']
        checks[phase+'_inventory_bytes']=sum(x['bytes'] for x in c['files'])==sum(storage[k] for k in ('sqlite_main_bytes','sqlite_wal_bytes','sqlite_journal_bytes'))
        checks[phase+'_pages']=sum(x['pages'] for x in c['files'])==c['pages'] and sum(x['resident_pages'] for x in c['files'])==c['resident_pages'] and all(x['pages']==(x['bytes']+c['page_size']-1)//c['page_size'] and 0<=x['resident_pages']<=x['pages'] for x in c['files'])
        checks[phase+'_residency']=c['established'] and c['inventory_complete'] and c['requested']==r['cache_state'] and c['error'] is None and all(x['resident_pages']==(0 if r['cache_state']=='cold' else x['pages']) for x in c['files'])
        row[phase+'_pages']=[c['resident_pages'],c['pages']]
    rows.append(row)
print('check totals',dict(collections.Counter(k for row in rows for k,v in row['checks'].items() if v)))
print('failures',[(row['path'],[k for k,v in row['checks'].items() if not v]) for row in rows if not all(row['checks'].values())]); print('records',sum(r['requests'] for r in rows))
print('original verdict',report['status'],exit_status,'original errors',len(report['acceptance_errors']))
out={'scope':'Original frozen V40 evidence readback only. No new trial, alternative comparison or acceptance credit. Cache checks concern recorded stopped private database pages, not OS/global/model caches.','archive_sha256':hashlib.file_digest(p.open('rb'),'sha256').hexdigest(),'report_sha256':report_hash,'original_exit':exit_status,'original_status':report['status'],'original_errors':report['acceptance_errors'],'rows':rows}
Path('/tmp/r2_v40_receipt_audit.json').write_text(json.dumps(out,indent=2)+'\n')
