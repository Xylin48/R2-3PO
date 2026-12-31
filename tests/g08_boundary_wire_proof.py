"""Stopped evidence only. Recompute audit and stage transport chains; never infer eligibility."""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3


def digest(*fields):
    def number(v):
        assert type(v) is int and 0 <= v < 2**63
        return v.to_bytes(8, 'big')
    return hashlib.sha256(b''.join(number(v) if type(v) is int else number(len(v))+v for v in fields)).digest()


class Wire:
    def __init__(self, raw):
        assert type(raw) is bytes and len(raw) <= 2048
        self.raw = raw
        self.at = 0
    def take(self, n):
        assert type(n) is int and 0 <= n <= len(self.raw)-self.at
        result = self.raw[self.at:self.at+n]
        self.at += n
        return result
    def number(self):
        n = int.from_bytes(self.take(8), 'big')
        assert n < 2**63
        return n
    def numbers(self, n):
        return tuple(self.number() for _ in range(n))
    def text(self):
        s = self.take(self.number())
        assert b'\0' not in s
        s.decode('utf-8')
        return s
    def end(self):
        assert self.at == len(self.raw)
    def key(self):
        return self.take(16), self.number(), self.number()
    def revision(self):
        return self.key(), *self.numbers(4), self.take(32)
    def assessment(self):
        return (*self.numbers(6), self.revision(), self.text(), self.take(32), self.take(32))
    def page(self):
        return (*self.numbers(5), *(self.take(32) for _ in range(4)), self.text())
    def cursor(self):
        value = self.numbers(8), self.take(32), self.assessment(), self.page()
        self.end()
        return value


def header(raw, mid):
    w=Wire(raw)
    workspace=w.take(16)
    thread,start,candidate,epoch,total=w.numbers(5)
    target,journal,review,inventory,seed=(w.take(n) for n in (16,16,32,32,32))
    done,after,last_receipt,last_version=w.numbers(4)
    assessment_tail=w.take(32)
    sources,classified,cue,subject,obj,synth_receipt,synth_version=w.numbers(7)
    synthesis,audit=w.take(32),w.take(32)
    predicate,scope,stored=w.text(),w.text(),w.take(32)
    w.end()
    assert workspace!=bytes(16) and total==done==53 and sources>=done and predicate and scope
    assert seed==digest(b'R2-CI-extended-semantic-session-v1',thread,start,candidate,epoch,total,target,journal,review,inventory)
    assert stored==mid==digest(b'R2-CI-extended-manifest-v1',workspace,seed,assessment_tail,synthesis,audit,predicate,scope,after,last_receipt,last_version,sources,classified,cue,subject,obj,synth_receipt,synth_version)
    return dict(workspace=workspace,thread=thread,start=start,candidate=candidate,epoch=epoch,total=total,seed=seed,done=done,after=after,last_receipt=last_receipt,last_version=last_version,assessment_tail=assessment_tail,sources=sources,subject=subject,obj=obj,synth_receipt=synth_receipt,synth_version=synth_version,synthesis=synthesis,audit=audit)


def audit_proof(work, knowledge, placement, start):
    seed,candidate=work.execute('SELECT seed,candidate FROM ci_extended_session WHERE thread=1 AND start_version=?',(start,)).fetchone()
    tail=work.execute('SELECT chain,through_count FROM ci_extended_synthesis WHERE thread=1 AND start_version=? ORDER BY through_count DESC LIMIT 1',(start,)).fetchone()
    report=[]
    for r in work.execute('SELECT * FROM ci_extended_audit_cursor WHERE thread=1'):
        _,key,synthesis,*fields,progress=r
        we,ie,identity,ws,is_,after,visited,assessed,through=fields
        assert tail is not None and tail==(synthesis,53)
        assert key==digest(b'R2-CI-prepared-audit-key-v1',seed,placement)
        assert after>0 and visited>0 and 0<=through<=assessed<=53 and assessed<=visited
        a=work.execute('SELECT chain,ref FROM ci_extended_assessment WHERE thread=1 AND start_version=? AND ordinal=?',(start,assessed)).fetchone() if assessed else (seed,0)
        p=work.execute('SELECT chain FROM ci_extended_synthesis WHERE thread=1 AND start_version=? AND through_count=?',(start,through)).fetchone() if through else (seed,)
        assert a[1]<=after and progress==digest(b'R2-CI-prepared-extended-audit-cursor-v1',placement,seed,synthesis,a[0],p[0],*fields)
        def epoch(db,scope):
            row=db.execute('SELECT serial FROM ci_extended_audit_epoch WHERE scope=?',(scope,)).fetchone()
            return row[0] if row else 0
        current=(epoch(work,1),epoch(knowledge,candidate),epoch(knowledge,0),work.execute('PRAGMA schema_version').fetchone()[0],knowledge.execute('PRAGMA schema_version').fetchone()[0])
        report.append(dict(visited=visited,assessed=assessed,through=through,checksum=progress.hex(),current_epoch_schema_match=tuple(fields[:5])==current))
    return report


def stage_proof(db, work, start):
    reports=[]
    for mid,raw,position,cursor,checksum,seal in db.execute('SELECT id,header,position,cursor,checksum,seal FROM ci_extended_manifest_v1 ORDER BY id'):
        h=header(raw,mid)
        assert h['thread']==1 and h['start']==start
        assert work.execute('SELECT seed,candidate FROM ci_extended_session WHERE thread=1 AND start_version=?',(start,)).fetchone()==(h['seed'],h['candidate'])
        assert work.execute('SELECT ref,receipt,version,chain FROM ci_extended_assessment WHERE thread=1 AND start_version=? ORDER BY ordinal DESC LIMIT 1',(start,)).fetchone()==(h['after'],h['last_receipt'],h['last_version'],h['assessment_tail'])
        assert work.execute('SELECT receipt,version,chain FROM ci_extended_synthesis WHERE thread=1 AND start_version=? ORDER BY through_count DESC LIMIT 1',(start,)).fetchone()==(h['synth_receipt'],h['synth_version'],h['synthesis'])
        frames=db.execute('SELECT position,kind,source_ref,generation,owner,native_id,page_end,payload FROM ci_extended_frame_v1 WHERE manifest=? ORDER BY position',(mid,)).fetchall()
        assert len(frames)==position
        visited=ref=roots=support=later=disputed=subject_seen=object_seen=through=0
        prior=mid; assessment=None; page=None; assessment_chain=page_chain=assessment_after=h['seed']
        state={}
        for i,(pos,kind,sref,gen,owner,native,end,payload) in enumerate(frames,1):
            assert pos==i
            w=Wire(payload);assert w.number()==kind
            due=roots>through and (roots-through==2 or roots==h['done'])
            if kind==1:
                assert not due and visited<h['sources']
                item_ref,roles=w.numbers(2);key=w.key();observed=w.revision()
                assert (sref,gen,owner,native,end)==(item_ref,*key,None) and observed[0]==key
                assert item_ref>ref and 0<roles<=31 and observed[1]>=observed[2]>0
                assert bool(roles&1)==(item_ref==h['subject']) and bool(roles&2)==(item_ref==h['obj'])
                fields=[b'R2-CI-extended-manifest-frame-v1',prior,kind,item_ref,roles,*key,observed[1],observed[2],observed[-1]]
                if owner==2:
                    a=w.assessment();ordinal,ar,rid,ver,slot,ak,rev,note,ap,ac=a
                    assert ordinal==roots+1 and ar==item_ref and rev[0]==key and rev[1]<=observed[1] and rev[2:]==observed[2:]
                    exact=work.execute('SELECT ordinal,ref,receipt,version,slot,kind,generation,native_id,observation,revision,digest,note,prior,chain FROM ci_extended_assessment WHERE thread=1 AND start_version=? AND ordinal=?',(start,ordinal)).fetchone()
                    assert exact==(ordinal,ar,rid,ver,slot,ak,key[0],key[2],rev[1],rev[2],rev[-1],note.decode(),ap,ac)
                    assert ap==assessment_chain and ac==digest(b'R2-CI-extended-assessment-v1',h['seed'],ap,ordinal,ar,rid,ver,slot,key[0],key[2],rev[1],rev[2],rev[-1],ak,note)
                    assessment=a;assessment_chain=ac;roots+=1
                    assert ak==1 # original fixture accepts only support
                    support+=1;later+=int(not roles&3)
                    fields.append(ac)
                else:
                    assert owner==5 and not roles&3 and visited-roots<h['sources']-h['done']
                subject_seen|=int(item_ref==h['subject']);object_seen|=int(item_ref==h['obj']);ref=item_ref;visited+=1
            else:
                assert kind==2 and due and (sref,gen,owner,native)==(None,None,None,None)
                p=w.page();rid,ver,lo,hi,prev_receipt,pp,before,after,pc,note=p
                assert end==hi and (lo,hi)==(through,roots) and prev_receipt==(page[0] if page else 0) and pp==page_chain and before==assessment_after and after==assessment_chain
                exact=work.execute('SELECT receipt,version,from_count,through_count,coalesce(prior_receipt,0),prior,assessment_before,assessment_after,chain,note FROM ci_extended_synthesis WHERE thread=1 AND start_version=? AND through_count=?',(start,hi)).fetchone()
                assert exact==(*p[:-1],note.decode())
                assert pc==digest(b'R2-CI-extended-synthesis-v1',h['seed'],h['assessment_tail'],rid,ver,lo,hi,prev_receipt,pp,before,after,note)
                page=p;through=hi;page_chain=pc;assessment_after=after
                fields=[b'R2-CI-extended-manifest-frame-v1',prior,kind,pc]
            current=w.take(32);w.end();assert current==digest(*fields);prior=current
            state[i]=((visited,ref,roots,support,later,disputed,subject_seen,object_seen),prior,assessment,page)
        def cursor_check(raw,pos):
            actual=Wire(raw).cursor();expected=state[pos]
            assert actual[:2]==expected[:2]
            if expected[2] is not None: assert actual[2]==expected[2]
            else: assert actual[2][0]==0 and actual[2][-1]==h['seed']
            if expected[3] is not None: assert actual[3]==expected[3]
            else: assert actual[3][3]==0 and actual[3][-2]==h['seed']
        if position:
            assert checksum==digest(b'R2CI-stage-v1',mid,position,cursor);cursor_check(cursor,position)
        else: assert cursor is None and checksum is None and seal is None
        complete=(subject_seen and object_seen and visited==h['sources'] and roots==through==h['done'] and (ref,assessment[2],assessment[3],assessment_chain)==(h['after'],h['last_receipt'],h['last_version'],h['assessment_tail']) and (page[0],page[1],page_chain)==(h['synth_receipt'],h['synth_version'],h['synthesis']))
        assert bool(seal)==bool(complete)
        if seal: assert seal==digest(b'R2-CI-extended-manifest-seal-v1',mid,prior,support,later,disputed)
        v=db.execute('SELECT position,cursor,checksum,verified FROM ci_extended_verify_v1 WHERE manifest=?',(mid,)).fetchone()
        if v:
            vp,vc,vhash,verified=v
            assert seal and 0<vp<=position and verified==int(vp==position)
            assert vhash==digest(b'R2CI-stage-v1',seal,vp,vc);cursor_check(vc,vp)
        reports.append(dict(manifest=mid.hex(),position=position,roots=roots,through=through,sealed=bool(seal),verified_position=v[0] if v else 0,verified=bool(v and v[3]),header_audit=h['audit'].hex(),frame_chain=prior.hex()))
    return reports


def verify(workspace,start=56):
    workspace=Path(workspace).resolve()
    manifest=json.loads((workspace/'cognitive-prepared/split-projection.json').read_text())
    placement=bytes.fromhex(manifest['placement']+manifest['delivery'][5])
    assert len(placement)==32
    def ro(p): return closing(sqlite3.connect(p.as_uri()+'?mode=ro',uri=True))
    with ro(workspace/'cognitive-workspace.db') as work, ro(workspace/'cognitive-prepared/knowledge.db') as knowledge:
        audit=audit_proof(work,knowledge,placement,start)
        ws=stage_proof(work,work,start);ks=stage_proof(knowledge,work,start)
        return dict(audit=audit,workspace_stages=ws,knowledge_stages=ks)

if __name__=='__main__':
    import sys
    print(json.dumps(verify(sys.argv[1],int(sys.argv[2]) if len(sys.argv)>2 else 56),indent=2))
