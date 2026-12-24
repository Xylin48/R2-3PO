import sys, json, sqlite3, hashlib
from pathlib import Path
from contextlib import closing
from collections import Counter
from r2_cognitive_cross_revision_plan import cross_revision_plan, cross_trial_directory, retained_cross_binary, evaluate_cross_revision
from r2_cognitive_model_replay import load_matrix, retained_native_context, select_requests
from r2_cognitive_model_observation import verify_model_transcript
from r2_cognitive_native_conversation_receipt import native_conversation_receipt, require_complete_archive
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_workload_receipts import verify_retained_original_action, comparison_evidence, projection_completion
from r2_cognitive_cache_protocol import verify_retained_cache, cache_matches_storage
from r2_cognitive_layout_fixture import projection_receipt
from r2_cognitive_resource_observation import resource_delta
from r2_cognitive_workload_args import parse_workload_args
from r2_cognitive_workload_scenarios import scenario_plan
from r2_offline_conversation_integration import CONVERSATION_OPENING
root = Path(sys.argv[1]).resolve(strict=True)
report = json.loads((root/'workload-progress.json').read_bytes())
config = vars(parse_workload_args('--layout-matrix --scenario-mix --restart-before-drain --restart-foreground --concurrent-writes --resource-baseline-window --history 4096 --turns 32 --batch 4 --context 8192 --drain-seconds 180 --repeat 2 --drain-observer paired'.split()))
config['cache_protocol']='paired'
revisions={'baseline':'d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc','candidate':'fc96ccb1736302296be85afd9fcac85218de81e8'}
errors=evaluate_cross_revision(report,config,revisions)
assert errors==report['acceptance_errors'] and len(errors)==46
comp=comparison_evidence(report['results']); assert comp==report['comparison']
projection=projection_completion(report['results']); assert projection==report['closed_projection']
try: load_matrix(root)
except ValueError as e:
    refusal=str(e); assert refusal=='unmatched corpus or model controls'
else: raise AssertionError('original strict matrix unexpectedly accepted')
common=report['common_template']; commonroot=root/'common-source'; ws=commonroot/'workspace'
receipt=native_conversation_receipt(ws); original_rows,gen=native_snapshot(ws)
require_complete_archive(receipt,original_rows,'independent/common')
assert receipt==common['native_conversations'] and gen.hex()==common['native_generation'] and len(original_rows)==common['initial_native_rows']
with (commonroot/'source-on').open('rb') as f: assert hashlib.file_digest(f,'sha256').hexdigest()==common['source_binary_sha256']
verify_retained_original_action(commonroot,common['original_action_sha256'])
plan=cross_revision_plan(2,'paired','paired')
assert len(plan)==len(report['planned'])==len(report['results'])==40
results=[]; checks=Counter(); ref=None; control_ordinals=Counter()
for i,(want,entry,t) in enumerate(zip(plan,report['planned'],report['results'])):
    assert all(entry[k]==v and type(entry[k]) is type(v) for k,v in want.items()) and entry['status']=='completed' and entry['result_index']==i
    assert t['source_revision']==revisions[entry['source']]
    trialroot=cross_trial_directory(root,entry); w=trialroot/'workspace'
    binary=retained_cross_binary(root,entry); assert binary==t['binary_sha256']; checks['binary']+=1
    verify_model_transcript(trialroot,t['model_observation'],CONVERSATION_OPENING,strict=entry['source']!='baseline',enabled=entry['enabled'],foreground_requests=t['foreground_requests']); checks['transport']+=1
    verify_retained_original_action(trialroot,t['original_action_sha256']); checks['original_action']+=1
    verify_retained_cache(trialroot,t); checks['cache_files']+=1
    assert cache_matches_storage(t['cache_start'],t['cache_state'],t['initial_storage']); checks['initial_cache_storage']+=1
    assert cache_matches_storage(t['restart']['cache_start'],t['cache_state'],t['restart']['previous_closed_storage']); checks['restart_cache_storage']+=1
    rows,fg,hist=retained_native_context(trialroot,t,common,original_rows,config['history']); checks['native_context']+=1
    req=select_requests(trialroot/'model-transcript.json',t,native_rows=rows,foreground_events=fg,historical_events=hist); checks['exact_requests']+=1
    assert [(s['kind'],r['marker']) for r,s,p in req]==scenario_plan(config['turns'],True,restart=True)
    controls=[r['control_sha256'] for r,s,p in req]
    if ref is None: ref=controls
    for ordinal,(a,b) in enumerate(zip(ref,controls)):
        if a!=b: control_ordinals[ordinal]+=1
    result={'index':i,'entry':want,'binary_sha256':binary,'native_rows':len(rows),'foreground':len(fg),'bad_contexts':[{'kind':s['kind'],'checks':s['checks'],'event_ids':[x['event'] for x in s['native_sources']],'marker':r['marker']} for r,s,p in req if not s['passed']]}
    if entry['physical_layout']=='four-file':
        cut=projection_receipt(w,verify_current_rows=True); cut['current']=cut['acknowledged']==cut['applied']==cut['head']; assert cut==t['closed_projection']; result['projection']=cut; checks['actual_projection']+=1
    delta=resource_delta(t['ready_resources'],t['foreground_resources']); assert delta==t['foreground_resource_delta']; checks['resource_delta']+=1
    result['db_checks']=[]
    for dbp in sorted(w.rglob('*.db')):
        with closing(sqlite3.connect(dbp.as_uri()+'?mode=ro',uri=True,timeout=5)) as db:
            db.execute('PRAGMA query_only=ON'); assert db.execute('PRAGMA integrity_check').fetchall()==[('ok',)]; assert not db.execute('PRAGMA foreign_key_check').fetchall()
        result['db_checks'].append(str(dbp.relative_to(w))); checks['db_integrity_and_fk']+=1
    results.append(result)
    print(i, want, result['native_rows'], result['foreground'],len(result['bad_contexts']),flush=True)
out={'original_acceptance_exit':2,'errors':errors,'comparison':comp,'projection':projection,'strict_loader_refusal':refusal,'checks':dict(checks),'common_native_rows':len(original_rows),'total_native_rows':sum(t['native_rows'] for t in results),'total_foreground':sum(t['foreground'] for t in results),'bad_contexts':sum(len(t['bad_contexts']) for t in results),'control_ordinals':dict(control_ordinals),'trials':results}
assert out['total_native_rows']==170520 and out['total_foreground']==1400 and out['bad_contexts']==16
Path('independent-readback.json').write_text(json.dumps(out,indent=2,sort_keys=True,allow_nan=False)+'\n')
