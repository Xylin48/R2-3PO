"""Independent stopped-state and timing reader; no live DB probes."""
import argparse, collections, csv, hashlib, json, sqlite3, statistics, zipfile
from contextlib import closing
from pathlib import Path

TEXT={'kind','phase','obs_phase','file','func'}
def read_trace(path):
    lines=path.read_text().splitlines();assert lines[0]=='version\t1'
    rows=[{k:(v if k in TEXT else int(v)) for k,v in row.items()}
          for row in csv.DictReader(lines[1:-1],delimiter='\t')]
    assert lines[-1].split('\t')==['END',str(len(rows)),'0','0'], (path,lines[-1])
    assert len({r['seq'] for r in rows})==len(rows)
    scopes={r['scope']:r for r in rows if r['kind']=='delivery'}
    assert len(scopes)==sum(r['kind']=='delivery' for r in rows)
    for r in rows:
        assert 0<r['wall0']<=r['wall1'] and 0<=r['cpu0']<=r['cpu1']
        assert r['cat_cpu']<=r['cpu1']-r['cpu0'] and r['cat_wall']<=r['wall1']-r['wall0']
        if r['scope']:
            b=scopes[r['scope']]
            assert r['thread']==b['thread'] and r['operation']==b['operation']
            assert b['wall0']<=r['wall0']<=r['wall1']<=b['wall1']
            assert b['cpu0']<=r['cpu0']<=r['cpu1']<=b['cpu1']
        if r['kind']=='role':
            assert r['role'] in (0,1) and r['cat_calls'] in (0,1)
            assert r['changes0']==r['changes1']
            if r['rc']==0:
                assert r['cat_calls']==1 and r['cursor']>=0
    return rows

def compact(value): return json.dumps(value,sort_keys=True,separators=(',',':'),ensure_ascii=False).encode()
def sha(data): return hashlib.sha256(data).hexdigest()
def read_requests(records):
    return [{k:v for k,v in r.items() if k!='request_elapsed_ns'} for r in records]
def measure(rows):
    return {'count':len(rows),'cpu_ns':sum(r['cpu1']-r['cpu0'] for r in rows),
            'wall_ns':sum(r['wall1']-r['wall0'] for r in rows),
            'nested_catalog_cpu_ns':sum(r['cat_cpu'] for r in rows),
            'nested_catalog_wall_ns':sum(r['cat_wall'] for r in rows)}
def group(rows,fields):
    out=collections.defaultdict(list)
    for r in rows:out[tuple(r[f] for f in fields)].append(r)
    return [{**dict(zip(fields,key)),**measure(v)} for key,v in sorted(out.items())]
def inspect_window(rows,first,last):
    window=[r for r in rows if first<=r['wall0']<=r['wall1']<=last]
    partial=[r for r in rows if r['wall1']>=first and r['wall0']<=last and not (first<=r['wall0']<=r['wall1']<=last)]
    role=[r for r in window if r['kind']=='role']
    scopes=[r for r in window if r['kind']=='delivery']
    whole_ids={r['scope'] for r in scopes}
    result={'interval_ns':last-first,'partial_spans':collections.Counter(r['kind'] for r in partial),
            'span_totals':group(window,['kind']),'role_callsites':group(role,['operation','phase','obs_phase','file','func','line','role','rc']),
            'dispatch_lanes':group([r for r in window if r['kind']=='dispatch'],['extra1','extra2','extra3','rc']),
            'delivery_results':group(scopes,['operation','rc']), 'observations':group([r for r in window if r['kind']=='observation'],['role','rc']),
            'scopes':[]}
    for s in scopes:
        sub=[r for r in window if r['scope']==s['scope'] and r['kind']!='delivery'];roles=[r for r in sub if r['kind']=='role']
        commit=[r for r in sub if r['kind'] in ('target-commit','source-commit')]
        b=[r for r in sub if r['kind']=='boundary']
        # Actual reservation and mutation boundaries, not change counters alone.
        before=[r for r in roles if r['phase'] in ('both-reserved','pre-replay')]
        post=[r for r in roles if r['phase'] in ('post-meta','post-ack')]
        if s['rc'] in (1,3):
            assert len(commit)==1 and commit[0]['rc']==0
            assert sum(r['phase']=='both-reserved' for r in b)==1
            assert s['first']>0 and s['last']>=s['first']
            assert any(r['phase']=='release' for r in b)
        total=measure([s]);subrole=measure(roles)
        assert subrole['cpu_ns']<=total['cpu_ns']
        result['scopes'].append({'scope':s['scope'],'operation':s['operation'],'rc':s['rc'],'first':s['first'],'last':s['last'],
            'observation':s['obs'],'dispatch':s['dispatch'],'total':total,'role':subrole,'commit':measure(commit),
            'pre_mutation_role':measure(before),'post_mutation_role':measure(post),
            'boundaries':[{k:r[k] for k in ('phase','wall0','db','other','txn0','txn1','other_txn','changes0','changes1','other_changes','first','last')} for r in b],
            'role_callsites':group(roles,['phase','file','func','line','role','rc'])})
    result['role_inside_complete_delivery']=measure([r for r in role if r['scope'] in whole_ids])
    result['role_outside_delivery']=measure([r for r in role if not r['scope']])
    result['role_inside_partial_delivery']=measure([r for r in role if r['scope'] and r['scope'] not in whole_ids])
    # Parent totals are inclusive. Never add scope, role and nested catalog CPU.
    return result

def arm_readback(trial,archive,profile):
    from r2_cognitive_layout_fixture import projection_receipt
    from r2_cognitive_compatibility import native_snapshot
    root=trial/'workspace';result=json.loads((trial/'result.json').read_text())
    assert result['events']==list(range(65,70)) and result['initial_counts']==[52,46] and result['final_counts']==[52,51]
    assert result['assessment_semantic_sha256']=='c383c24ed7f0b46fb4e2e09d7156abde3a2bd2c6ee8b0fe43e2aa574cc38fb26'
    assert result['initial_projection']['head']==result['initial_projection']['acknowledged']==result['initial_projection']['applied']==9646
    assert result['initial_projection']['ack_digest']=='ec2ed943bee52a494192074e5012245e804bdade107fe7f0300b11b12aaa99af'
    binary=sha((trial/'r2-offline-conversation').read_bytes());assert binary==result['binary_sha256']
    records=json.loads((trial/'model-transcript.json').read_text())['records'];assert len(records)==5
    assert [r['request_elapsed_ns'] for r in records]==result['request_elapsed_ns']
    assert all(r['phase']=='restart_process' and r['stage']=='concept_reasoning' and r['response'] is not None for r in records)
    actual=read_requests(records)
    with zipfile.ZipFile(archive) as z:
        assert z.testzip() is None
        baseline=read_requests(json.loads(z.read('control-1/model-transcript.json'))['records'])
    requests_equal=actual==baseline
    cut=projection_receipt(root,verify_current_rows=True)
    native,generation=native_snapshot(root);assert len(native)==4230
    db_checks={}
    for p in sorted(root.rglob('*.db')):
        with closing(sqlite3.connect(p.as_uri()+'?mode=ro',uri=True)) as db:
            integrity=db.execute('PRAGMA integrity_check').fetchall();fk=db.execute('PRAGMA foreign_key_check').fetchall()
            assert integrity==[('ok',)] and not fk
            db_checks[str(p.relative_to(root))]={'integrity':integrity,'fk':fk}
    assert len(db_checks)==9
    report={'result':result,'exact_archived_request_reply_match':requests_equal,'request_reply_sha256':sha(compact(actual)),
            'archived_request_reply_sha256':sha(compact(baseline)), 'projection':cut,'native_generation':generation.hex(),
            'native_sha256':sha(compact(sorted(native.items()))),'db_checks':db_checks}
    inventory=[json.loads(r['request']['messages'][-1]['content']).get('extended_inventory') for r in records]
    report['request_inventory']=inventory
    if profile:
        traces=list(trial.parent.glob(trial.name+'-role.*.tsv'));assert len(traces)==1,traces
        rows=read_trace(traces[0]);clocks=[result['observer_started_ns']+v for v in result['request_elapsed_ns']]
        assert len(clocks)==5
        offers=sorted([r for r in rows if r['kind']=='reasoning-request'],key=lambda r:r['wall0']);assert len(offers)==5
        aligned=[]
        for i,(r,clock,wire) in enumerate(zip(offers,clocks,inventory)):
            assert r['wall1']<=clock and (i==0 or clocks[i-1]<r['wall0'])
            actual_state={'observed_complete':bool(r['extra1']),'epoch':r['extra2'],'native_phase':r['extra3'],
                          'visited':r['cursor'],'current':r['key'],'current_text':r['other_changes']}
            parity=wire is not None and wire['complete_observed_inventory']==actual_state['observed_complete'] and wire.get('epoch')==actual_state['epoch'] and wire.get('native_sweep_validated')==(actual_state['native_phase']==3)
            if parity and actual_state['native_phase']==3:
                parity=(wire.get('native_dependencies_attempted'),wire.get('native_dependencies_current'),wire.get('admissible_life_log_roots'))==(actual_state['visited'],actual_state['current'],actual_state['current_text'])
            aligned.append({'event':65+i,'request_ns':clock,'input_snapshot':actual_state,'wire_inventory':wire,'matching_input_state':parity})
        report['request_time_inventory_readback']=aligned
        report['timing']=inspect_window(rows,clocks[0],clocks[-1]);report['trace_sha256']=sha(traces[0].read_bytes());report['trace_rows']=len(rows)
        # Authenticate observed successful group boundaries against final stopped rows.
        ep=root/'cognitive-prepared/episodic.db';kn=root/'cognitive-prepared/knowledge.db'
        with closing(sqlite3.connect(ep.as_uri()+'?mode=ro',uri=True)) as source,closing(sqlite3.connect(kn.as_uri()+'?mode=ro',uri=True)) as target:
            source.execute('BEGIN');target.execute('BEGIN');verified=[]
            for s in report['timing']['scopes']:
                if s['rc'] not in (1,3):continue
                a=source.execute('SELECT last,digest FROM r2_ci_projection_group_v1 WHERE first=?',(s['first'],)).fetchall()
                b=target.execute('SELECT last,digest FROM r2_ci_projection_group_receipt_v1 WHERE first=?',(s['first'],)).fetchall()
                assert len(a)==1 and a==b and a[0][0]==s['last']
                assert s['last']<=cut['applied'] and (s['rc']!=3 or s['last']<=cut['acknowledged'])
                verified.append({'scope':s['scope'],'first':s['first'],'last':s['last'],'digest':a[0][1].hex(),'operation':s['operation']})
        report['verified_successful_scopes']=verified
    return report

def aggregate(root):
    names=['control-1','profile-1','profile-2','control-2'];rs={n:json.loads((root/n/'readback.json').read_text()) for n in names};first=rs[names[0]]
    exact=all(r['exact_archived_request_reply_match'] and r['request_reply_sha256']==first['request_reply_sha256'] for r in rs.values())
    native=all(r['native_sha256']==first['native_sha256'] and r['native_generation']==first['native_generation'] for r in rs.values())
    assessed=all(r['result']['assessment_rows_sha256']==first['result']['assessment_rows_sha256'] for r in rs.values())
    current=all(r['projection']['current_rows_verified'] for r in rs.values())
    timings={n:rs[n]['result']['offer_span_ns'] for n in names}
    return {'samples_ns':timings,'mean_control_ns':statistics.mean(timings[n] for n in ('control-1','control-2')),
            'mean_profile_ns':statistics.mean(timings[n] for n in ('profile-1','profile-2')),
            'exact_transport_matches_archive':exact,'native_exact':native,'assessment_rows_exact':assessed,
            'all_current_projection':current,'profiles':{n:{'trace_rows':rs[n]['trace_rows'],'request_inventory_match':all(x['matching_input_state'] for x in rs[n]['request_time_inventory_readback']),
                       'span_totals':rs[n]['timing']['span_totals'],'verified_scope_count':len(rs[n]['verified_successful_scopes'])} for n in ('profile-1','profile-2')},
            'qualification_credit':False,'note':'Inclusive nested timing; measurement overlay only, not an optimized candidate or full original host qualification.'}

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('trial',type=Path);parser.add_argument('--archive',type=Path);parser.add_argument('--profile',action='store_true');parser.add_argument('--aggregate',action='store_true');parser.add_argument('--trace',action='store_true');a=parser.parse_args()
    if a.trace: out=group(read_trace(a.trial),['kind'])
    elif a.aggregate: out=aggregate(a.trial)
    else: out=arm_readback(a.trial,a.archive,a.profile)
    print(json.dumps(out,sort_keys=True,indent=2))
