"""Independent stopped decision, delivery and ACK proof for the original fixture.
Not a qualification verifier. Historical adoption is not current eligibility or attributed use.
"""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
from g08_boundary_wire_proof import Wire, digest, header, verify as transport_proof


def verify(workspace,start=56):
    workspace=Path(workspace).resolve()
    report=transport_proof(workspace,start)
    def ro(path): return closing(sqlite3.connect(path.as_uri()+'?mode=ro',uri=True))
    transcript=json.loads((workspace.parent/'model-transcript.json').read_text())['records']
    with ro(workspace/'cognitive-workspace.db') as work,ro(workspace/'cognitive-prepared/knowledge.db') as index:
        decisions=work.execute('SELECT workspace,receipt,manifest,seal,operation,note,state FROM ci_extended_decision_v1 ORDER BY receipt').fetchall()
        publications=index.execute('SELECT candidate,workspace,receipt,thread,version,manifest,seal,operation,note,slots FROM ci_extended_result_v1 ORDER BY receipt').fetchall()
        outputs=[]
        for ws,receipt,mid,seal,operation,note,state in decisions:
            thread,version,reason,wait=work.execute('SELECT thread,version,note,wait FROM ci_concept_reasoning WHERE id=?',(receipt,)).fetchone()
            assert (thread,reason,wait)==(1,note,1) and note=='Accept the scoped pattern as revisable.'
            raw,pos,stored_seal=work.execute('SELECT header,position,seal FROM ci_extended_manifest_v1 WHERE id=?',(mid,)).fetchone()
            h=header(raw,mid)
            assert h['workspace']==ws and h['thread']==thread and h['start']==start and receipt>h['synth_receipt'] and version>h['synth_version'] and stored_seal==seal
            assert work.execute('SELECT position,verified FROM ci_extended_verify_v1 WHERE manifest=?',(mid,)).fetchone()==(pos,1)
            offers=[]
            for r in transcript:
                if r.get('stage')!='concept_reasoning' or r.get('response') is None: continue
                try:
                    q=json.loads(r['request']['messages'][-1]['content']);s=q['extended_semantic_review'];a=json.loads(r['response']['message']['content'])
                except (KeyError,ValueError,TypeError): continue
                if q.get('candidate')==h['candidate'] and s.get('adoption_seal')==seal.hex():
                    assert s['synthesis_complete'] is True and s['integrated_rationales']==53 and s['next_rationales']==[]
                    assert s['review_pass']==(1 if start==2 else 2)
                    assert a=={'wait':True,'note':note,'classification':None,'knowledge':{'kind':'adopt_extended','seal':seal.hex()}}
                    offers.append(r['request_elapsed_ns'])
            assert offers
            matched=[p for p in publications if p[1:3]==(ws,receipt)]
            assert len(matched)<=1
            row=dict(receipt=receipt,checkpoint=version,manifest=mid.hex(),seal=seal.hex(),state=state,actual_adoption_offer_ns=offers,published=bool(matched),applied_ack=False)
            if matched:
                candidate,pws,pr,pt,pv,pm,ps,po,pn,slots=matched[0]
                assert (candidate,pws,pr,pt,pv,pm,ps,po,pn)==(h['candidate'],ws,receipt,thread,version,mid,seal,operation,note)
                assert index.execute('SELECT header,position,seal FROM ci_extended_manifest_v1 WHERE id=?',(mid,)).fetchone()==(raw,pos,seal)
                assert index.execute('SELECT position,verified FROM ci_extended_verify_v1 WHERE manifest=?',(mid,)).fetchone()==(pos,1)
                source_frames=work.execute('SELECT position,kind,payload FROM ci_extended_frame_v1 WHERE manifest=? ORDER BY position',(mid,)).fetchall()
                assert source_frames==index.execute('SELECT position,kind,payload FROM ci_extended_frame_v1 WHERE manifest=? ORDER BY position',(mid,)).fetchall()
                w=Wire(slots);count=w.number();assert 1<=count<=3;source_wires=[];slot_rows=[]
                for slot in range(1,count+1):
                    begin=w.at;rev=w.revision();source_wires.append(slots[begin:w.at]);key,obs,revision,status,known,dg=rev
                    slot_rows.append((slot,key[0],key[2],obs,revision,dg))
                w.end()
                assert slot_rows==work.execute('SELECT slot,generation,native_id,observation,revision,digest FROM ci_concept_reasoning_source WHERE receipt=? ORDER BY slot',(receipt,)).fetchall()
                assert operation==digest(b'R2CI-extended-adopt-v1',ws,receipt,version,seal,note.encode(),count,*source_wires)
                chain=operation;observations=0
                stored=index.execute('SELECT position,observation,revision,digest FROM ci_extended_delivery_source_v1 WHERE manifest=? ORDER BY position',(mid,)).fetchall()
                bypos={o[0]:o[1:] for o in stored}
                for position,kind,payload in source_frames:
                    if kind==1:
                        w=Wire(payload);assert w.number()==1;w.numbers(2);w.key();rev=w.revision()
                        obs,revision,dg=bypos.pop(position)
                        assert obs>=rev[1] and revision==rev[2] and dg==rev[-1]
                        chain=digest(b'R2-CI-delivery-source-v1',chain,payload[-32:],position,obs,dg);observations+=1
                    else: assert position not in bypos
                assert not bypos and observations==h['sources']
                serial,sources,saved_chain,proof=index.execute('SELECT serial,sources,chain,proof FROM ci_extended_delivery_proof_v1 WHERE manifest=?',(mid,)).fetchone()
                assert serial>=sources==observations and saved_chain==chain
                assert index.execute('SELECT serial FROM ci_extended_delivery_epoch_v1 WHERE manifest=?',(mid,)).fetchone()==(serial,)
                assert proof==digest(b'R2-CI-delivery-proof-v1',operation,mid,serial,sources,chain)
                row.update(delivery_sources=sources,delivery_chain=chain.hex(),delivery_proof=proof.hex(),applied_ack=state==2)
            else: assert state!=2
            outputs.append(row)
        assert len(publications)==sum(r['published'] for r in outputs)
        report['decisions']=outputs
        report['attributed_use']='not established by this stopped owner proof'
        return report

if __name__=='__main__':
    import sys
    print(json.dumps(verify(sys.argv[1],int(sys.argv[2]) if len(sys.argv)>2 else 56),indent=2))
