"""Read-only samples, never a cross-owner atomic proof or an adoption verdict."""
from contextlib import closing
import sqlite3
import time


def open_ro(path):
    return closing(sqlite3.connect(path.resolve().as_uri() + '?mode=ro', uri=True, timeout=.5))


def rows(db, query):
    return db.execute(query).fetchall()


def observe(workspace, start=56):
    work = workspace / 'cognitive-workspace.db'
    knowledge = workspace / 'cognitive-prepared/knowledge.db'
    a = time.monotonic_ns()
    with open_ro(work) as db:
        db.execute('BEGIN')
        pages = rows(db, f'SELECT receipt,version,from_count,through_count,hex(chain) FROM ci_extended_synthesis WHERE thread=1 AND start_version={int(start)} ORDER BY through_count')
        audit = rows(db, 'SELECT thread,hex(synthesis),catalog_after,visited,assessed,through_count FROM ci_extended_audit_cursor WHERE thread=1')
        manifest = rows(db, 'SELECT hex(id),position,hex(seal) FROM ci_extended_manifest_v1 ORDER BY id')
        verification = rows(db, 'SELECT hex(manifest),position,verified FROM ci_extended_verify_v1 ORDER BY manifest')
        decisions = rows(db, 'SELECT hex(d.workspace),d.receipt,hex(d.manifest),hex(d.seal),hex(d.operation),d.state,r.thread,r.version FROM ci_extended_decision_v1 d JOIN ci_concept_reasoning r ON r.id=d.receipt WHERE r.thread=1 ORDER BY d.receipt')
    b = time.monotonic_ns()
    with open_ro(knowledge) as db:
        db.execute('BEGIN')
        publication = rows(db, 'SELECT hex(workspace),receipt,hex(manifest),hex(seal),hex(operation),thread,version,hex(slots) FROM ci_extended_result_v1 WHERE thread=1 ORDER BY receipt')
        proof = rows(db, 'SELECT hex(manifest),sources,hex(chain),hex(proof) FROM ci_extended_delivery_proof_v1 ORDER BY manifest')
    c = time.monotonic_ns()
    assert [(r[2],r[3]) for r in pages] == [(i,min(i+2,53)) for i in range(0,2*len(pages),2)]
    tail = pages[-1][4] if pages and pages[-1][3] == 53 else None
    current_audit = [r for r in audit if tail and r[1] == tail]
    linked = [d for d in decisions if d[5] == 2 and any(p[:5] == d[:5] and p[5:7] == d[6:8] for p in publication) and any(p[0] == d[2] for p in proof)]
    return {'workspace_sample_ns':[a,b], 'knowledge_sample_ns':[b,c], 'pages':pages, 'audit':audit, 'audit_for_tail':current_audit, 'workspace_manifest':manifest, 'workspace_verification':verification, 'decision':decisions, 'knowledge_result':publication, 'knowledge_delivery_proof':proof, 'applied_with_matching_publication_and_proof':linked}
