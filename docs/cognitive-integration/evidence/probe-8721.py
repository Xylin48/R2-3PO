import json
import sqlite3
import sys
from pathlib import Path
from contextlib import closing

from r2_cognitive_prepared_host_runtime import archive_turn_digest

root = Path(sys.argv[1])
def rows(path, sql, args=()):
    with closing(sqlite3.connect(path.resolve().as_uri() + '?mode=ro', uri=True)) as db:
        return db.execute(sql, args).fetchall()

for mode in ('native', 'native-san', 'relocated', 'relocated-san', 'prepared', 'prepared-san', 'compat', 'compat-san'):
    run = root / mode / 'run'
    fixtures = list(run.rglob('acceptance.json'))
    output = []
    for receipt in sorted(fixtures):
        payload = json.loads(receipt.read_text())
        output.append({'receipt':str(receipt.relative_to(run)), 'keys':sorted(payload),
                       'layout':payload.get('layout'), 'scope':payload.get('scope')})
    print(json.dumps({'mode':mode,'exit':(run.parent / 'exit-status').read_text().strip(),'receipts':output}))
    if mode.startswith('native') or mode.startswith('relocated'):
        for pattern in ('full-native-run.jsonl', 'restore-result.json'):
            for verdict in sorted(run.rglob(pattern)):
                if pattern.endswith('.jsonl'):
                    payload = [json.loads(line) for line in verdict.read_text().splitlines()][-1]
                else:
                    payload = json.loads(verdict.read_text())
                print(json.dumps({'mode':mode, 'verdict':pattern, 'fields': sorted(payload),
                                  'results':{k:payload[k] for k in ('cases','original_native_action_preserved','status','revision','scope') if k in payload}}))
    if mode.startswith('prepared'):
        for path in sorted(run.rglob('failure-*')):
            w = path / 'workspace'
            mem = w / 'R2' / 'r2_memory.db'
            q = w / ('cognitive-single/roles.db' if 'one-file' in path.name else 'cognitive-queue.db')
            i = w / ('cognitive-single/roles.db' if 'one-file' in path.name else 'cognitive-prepared/episodic.db' if 'four-file' in path.name else 'cognitive-index.db')
            if not (mem.is_file() and i.is_file()):
                continue
            for (event, gen) in rows(mem, "SELECT event_id, generation FROM r2_log_conversations CROSS JOIN r2_ci_store_identity WHERE user_text=?", ('Phase G fixture accepted turn with refused archive publication',)):
                native_digest = archive_turn_digest(mem, gen, event)
                print(json.dumps({'mode':mode,'fixture':path.name,'event':event,'native_digest':native_digest,
                    'current':rows(i,'SELECT revision, lower(hex(digest)) FROM ci_source_revision WHERE owner=2 AND native_id=?', (event,)),
                    'receipts':rows(i,'SELECT revision,episode,lower(hex(digest)) FROM ci_turn_receipt WHERE owner=2 AND native_id=? ORDER BY revision', (event,)),
                    'ack':rows(q,'SELECT revision,episode,state FROM ci_job WHERE owner=2 AND native_id=? ORDER BY revision', (event,))}))
    if mode.startswith('compat'):
        for mem in run.rglob('r2_memory.db'):
            if mem.parent.parent.name != 'workspace':
                continue
            print(json.dumps({'mode':mode,'pending_learning':rows(mem,'select event_id from r2_log_pending_learning'),
                              'pending_self':rows(mem,'select event_id from r2_log_pending_self_reports'),
                              'native_archive':rows(mem,"select id, event_type, memory_saved from r2_log_events order by id desc limit 5")}))
