"""Independent trace attribution. Potential timing upper bounds, never a proof of safe reuse."""
import argparse, collections, json
from pathlib import Path
from readback import read_trace, measure

def attribute(rows,lo,hi):
    # Only fully observed scopes within the offer-to-offer interval.
    inside=lambda r:lo<=r['wall0']<=r['wall1']<=hi
    records=[r for r in rows if inside(r)]
    by_scope=collections.defaultdict(list)
    for r in records:
        if r['scope']:by_scope[r['scope']].append(r)
    eligible=[];unclassified=[];scoped=[];details=[]
    for scope,rs in sorted(by_scope.items()):
        outer=[r for r in rs if r['kind']=='delivery']
        if len(outer)!=1 or outer[0]['rc'] not in (1,3):continue
        outer=outer[0];roles=[r for r in rs if r['kind']=='role'];scoped.extend(roles)
        bounds=sorted([r for r in rs if r['kind']=='boundary'],key=lambda r:r['wall0'])
        begin=[r for r in bounds if r['phase']=='both-reserved']
        mutation=[r for r in bounds if r['phase'] in ('typed-mutate','ack-write')]
        if len(begin)!=1 or not mutation:
            unclassified.append(scope);continue
        a,b=begin[0]['wall1'],mutation[0]['wall0']
        prior={};repeats=[]
        for r in sorted(roles,key=lambda r:r['wall0']):
            if not (a<=r['wall0']<=r['wall1']<=b and r['rc']==0 and r['txn0']==r['txn1'] and r['txn0'] in (1,2) and r['changes0']==r['changes1']):continue
            key=(r['db'],r['role'],r['txn0'],r['changes0'],r['cursor'])
            if key in prior:repeats.append(r)
            else:prior[key]=r
        eligible.extend(repeats)
        details.append({'scope':scope,'operation':outer['operation'],'first':outer['first'],'last':outer['last'],
                        'pre_mutation_repeats':measure(repeats),'role_total':measure(roles),'delivery':measure([outer])})
    dispatch=[r for r in records if r['kind']=='dispatch']
    dispatch_ids={r['dispatch'] for r in dispatch}
    lanes=collections.defaultdict(list)
    for r in dispatch:lanes[(r['extra1'],r['extra2'],r['rc'])].append(r)
    return {'interval_ns':hi-lo,'role_checks':measure([r for r in records if r['kind']=='role']),
            'successful_delivery_role_checks':measure(scoped),'same_reservation_pre_mutation_repeats':measure(eligible),
            'successful_delivery_without_unambiguous_mutation_boundary':unclassified,'scope_details':details,
            'dispatch':measure(dispatch),'dispatch_lanes':[{'schedule_lane':k[0],'recurrent_lane':k[1],'status':k[2],**measure(rs)} for k,rs in sorted(lanes.items())],
            'role_inside_complete_dispatch':measure([r for r in records if r['kind']=='role' and r['dispatch'] in dispatch_ids]),
            'observed_repeat_wall_fraction':sum(r['wall1']-r['wall0'] for r in eligible)/(hi-lo) if hi>lo else None,
            'interpretation':'Repeated successful reads in a single observed reservation before first typed mutation. Same role, connection, txn state, change count and cursor. This bounds observed time in possible reuse sites, does not authenticate schema stability or establish removable checks, does not predict speedup.'}

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('trace',type=Path);p.add_argument('--from-ns',type=int);p.add_argument('--to-ns',type=int);a=p.parse_args();r=read_trace(a.trace)
    print(json.dumps(attribute(r,a.from_ns if a.from_ns is not None else min(x['wall0'] for x in r),a.to_ns if a.to_ns is not None else max(x['wall1'] for x in r)),indent=2,sort_keys=True))
