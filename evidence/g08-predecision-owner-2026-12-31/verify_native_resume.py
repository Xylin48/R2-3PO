"""Reconcile archived native verifier continuation and exact pending offer."""
import hashlib
import json
from contextlib import closing
from pathlib import Path
import struct
import sys
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode
from native_predecision import read_native_base
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_host_review import verified_choices

def hash_fields(*values):
    h=hashlib.sha256()
    for value in values:
        if isinstance(value,int):
            h.update(struct.pack(">Q",value))
        else:
            h.update(struct.pack(">Q",len(value)))
            h.update(value)
    return h.digest()

def extract(path, expected, root):
    assert digest(path)==expected
    with zipfile.ZipFile(path) as z:
        assert z.testzip() is None
        members=[n for n in z.namelist() if n.startswith("native/workspace/")]
        assert members
        z.extractall(root,members)
        return {n:json.loads(z.read("native/"+n+".json")) for n in ("result","stop","model-transcript")}

def main():
    root, stopped, resumed, donor, cue = (Path(p).resolve() for p in sys.argv[1:])
    first=extract(stopped,"1ed90c74c338648fab32970e818e4c1b86bdc57a5b81916a092e9348120be40f",root/"stopped")
    second=extract(resumed,"c20d58202b785782e447155d80339ca693f9f0f387b581e6e188208b6b588ef7",root/"resumed")
    source=root/"stopped/native/workspace"
    target=root/"resumed/native/workspace"
    before=boundary(source)
    after=boundary(target)
    assert json.loads(encode(before))==first["result"]["after"]==second["result"]["before"]
    assert json.loads(encode(after))==second["result"]["after"]
    assert first["stop"]["status"]==second["stop"]["status"]==0
    assert before["verify"]==[(73,0)] and after["verify"]==[(80,1)]
    assert before["stage"]==after["stage"] and before["audit"]==after["audit"]
    assert before["counts"]==after["counts"] and before["synthesis"]==after["synthesis"]
    assert native_snapshot(source)==native_snapshot(target)
    assert not first["model-transcript"]["records"]
    base=read_native_base(donor)
    records=second["model-transcript"]["records"]
    assert len(records)==1
    with (closing(db_ro(source/"cognitive-workspace.db")) as first_ws,
          closing(db_ro(target/"cognitive-workspace.db")) as second_ws,
          closing(db_ro(target/"cognitive-prepared/knowledge.db")) as knowledge):
        for tab,keys in (("ci_extended_frame_v1","manifest,position"),
                         ("ci_extended_assessment","thread,start_version,ordinal"),
                         ("ci_extended_synthesis","thread,start_version,through_count")):
            sql=f"SELECT * FROM {tab} ORDER BY {keys}"
            assert first_ws.execute(sql).fetchall()==second_ws.execute(sql).fetchall(),tab
        (candidate,),=second_ws.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
        (row,request,stage,answer),=list(verified_choices(records,candidate,base,defer=False))
        assert row==records[0] and answer["knowledge"]["kind"]=="adopt_extended"
        assert stage["synthesis_complete"] and stage["integrated_rationales"]==53
        decision,=second_ws.execute("SELECT workspace,receipt,manifest,seal,operation,state,note FROM ci_extended_decision_v1").fetchall()
        token,receipt,manifest,seal,operation,state,note=decision
        assert (receipt,state,note)==(81,1,answer["note"]) and seal.hex()==answer["knowledge"]["seal"]
        assert second_ws.execute("SELECT thread,version,wait,note FROM ci_concept_reasoning WHERE id=?",
                                 (receipt,)).fetchall()==[(1,82,1,note)]
        assert second_ws.execute("SELECT position,verified FROM ci_extended_verify_v1 WHERE manifest=?",
                                 (manifest,)).fetchall()==[(80,1)]
        slots=second_ws.execute("SELECT slot,generation,native_id,observation,revision,digest "
                                "FROM ci_concept_reasoning_source WHERE receipt=? ORDER BY slot",(receipt,)).fetchall()
        wire=[]
        for slot,generation,native_id,observation,revision,content in slots:
            assert slot==len(wire)+1 and len(generation)==16 and len(content)==32
            assert len([u for u in request["utterances"] if (u["slot"],u["native_event"],u["source_revision"])==
                        (slot,native_id,revision)])==1
            wire.append(generation+struct.pack(">QQQQQQ",2,native_id,observation,revision,1,1)+content)
        assert hash_fields(b"R2CI-extended-adopt-v1",token,receipt,82,seal,note.encode(),len(wire),*wire)==operation
        for table in ("ci_extended_result_v1","ci_extended_delivery_proof_v1"):
            assert knowledge.execute(f"SELECT count(*) FROM {table} WHERE manifest=?",(manifest,)).fetchone()==(0,)
    assert digest(cue)=="e433d891fbb079c11d45b69274d05a53e869c2387c7bb8c91fa37d7095c2317e"
    with zipfile.ZipFile(cue) as z:
        assert z.testzip() is None
        all_arms=json.loads(z.read("balanced-cue-suffix.json"))
        for n,arm in enumerate(all_arms,1):
            a=json.loads(z.read(f"{n}-{arm['kind']}/result.json"))
            assert a["after"]["verify"]==[[80,1]] and a["statuses"]==[2]*17+[3]*3
            assert a["after"]["protected_sha256"]=="25203b1bef58bab3b0d4ac4962686d9742093060c7553aff210d7f632606061e"
            assert a["cpu_ns"]==arm["cpu_ns"] and a["elapsed_ns"]==arm["elapsed_ns"]
    report=dict(original=first["result"],resume=second["result"],cue_arms=all_arms,
                checkpoint=82,operation=operation,request_elapsed_ns=records[0]["request_elapsed_ns"],
                effective_model_options=records[0]["request"]["options"],source_slots=slots,
                workspace_verification=after["verify"],pending_receipt=receipt,published=False)
    print(encode(report))
    (root/"native-independent-readback.json").write_text(encode(report)+"\n")

if __name__=="__main__":
    main()
