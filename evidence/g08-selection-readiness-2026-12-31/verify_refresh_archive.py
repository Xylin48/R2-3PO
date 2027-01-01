"""Read back refresh archives, unchanged predecision evidence, and native outcomes."""
from collections import Counter
from contextlib import closing
import hashlib
import json
from pathlib import Path
import struct
import sys
import zipfile

from authentic_boundary import boundary, db_ro, digest, encode
from native_predecision import read_native_base
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_compatibility_common import projection_ro
from r2_cognitive_host_review import verified_choices
from r2_cognitive_layout_fixture import load_manifest, read_group_tx
from r2_cognitive_prepared_cut_verification import RECEIPT
from summarize_refresh import read_events

def hash_fields(*values):
    h=hashlib.sha256()
    for value in values:
        if isinstance(value,int):
            h.update(struct.pack(">Q",value))
        else:
            h.update(struct.pack(">Q",len(value)))
            h.update(value)
    return h.digest()

def extract(archive, prefix, path):
    members=[n for n in archive.namelist() if n.startswith(prefix)]
    assert members
    # Inputs are authenticated action artifacts. Reject traversal anyway.
    assert all(not n.startswith("/") and ".." not in Path(n).parts for n in members)
    archive.extractall(path,members)
    return path/prefix

def projection_suffix(work, start, final):
    split=work/"cognitive-prepared"
    manifest=load_manifest(split)
    with closing(projection_ro(split/"episodic.db")) as source, closing(projection_ro(split/"knowledge.db")) as target:
        source.execute("BEGIN")
        target.execute("BEGIN")
        cursor=start["head"]
        prior=bytes.fromhex(start["ack_digest"])
        counts=Counter()
        unprojected=0
        while cursor<final["head"]:
            record=read_group_tx(source,manifest.binding,cursor)
            assert record.first==cursor+1
            counts.update((e.entity,e.operation) for e in record.events)
            if record.last<=final["applied"]:
                assert target.execute(f"SELECT last,prior,digest FROM {RECEIPT} WHERE first=?",
                    (record.first,)).fetchall()==[(record.last,prior,record.digest)]
            else:
                assert target.execute(f"SELECT first FROM {RECEIPT} WHERE first=?",
                                      (record.first,)).fetchall()==[]
                unprojected+=1
            prior=record.digest
            cursor=record.last
        assert cursor==final["head"]
    return {"unprojected_groups":unprojected,"events":[[*k,v] for k,v in sorted(counts.items())]}

def compare_rows(source, result):
    with closing(db_ro(source/"cognitive-workspace.db")) as a, closing(db_ro(result/"cognitive-workspace.db")) as b:
        for name, order in (
            ("ci_extended_assessment","thread,start_version,ordinal"),
            ("ci_extended_synthesis","thread,start_version,through_count"),
            ("ci_extended_frame_v1","manifest,position"),
        ):
            sql=f"SELECT * FROM {name} ORDER BY {order}"
            assert a.execute(sql).fetchall()==b.execute(sql).fetchall(),name
    assert native_snapshot(source)==native_snapshot(result)

def decision(work, records, base):
    with closing(db_ro(work/"cognitive-workspace.db")) as db, closing(db_ro(work/"cognitive-prepared/knowledge.db")) as k:
        rows=db.execute("SELECT workspace,receipt,manifest,seal,operation,state,note FROM ci_extended_decision_v1").fetchall()
        (candidate,),=db.execute("SELECT DISTINCT candidate FROM ci_extended_session").fetchall()
        if not rows:
            assert len(records)<=1
            completed=[r for r in records if r["response"] is not None]
            decisions=list(verified_choices(records,candidate,base,defer=False))
            assert len(completed)==len(decisions)
            transport=encode([{k:v for k,v in row.items() if k!="request_elapsed_ns"} for row in records])
            return {"none_at_stop":True,"transport_requests":len(records),
                    "scripted_replies":len(decisions),"transport_sha256":hashlib.sha256(transport.encode()).hexdigest()}
        (token,receipt,manifest,seal,operation,state,note),=rows
        (model,request,stage,answer),=list(verified_choices(records,candidate,base,defer=False))
        assert (receipt,state,note)==(81,1,answer["note"])
        assert seal.hex()==answer["knowledge"]["seal"] and answer["knowledge"]["kind"]=="adopt_extended"
        assert db.execute("SELECT thread,version,wait,note FROM ci_concept_reasoning WHERE id=?",(receipt,)).fetchall()==[(1,82,1,note)]
        assert db.execute("SELECT position,verified FROM ci_extended_verify_v1 WHERE manifest=?",(manifest,)).fetchall()==[(80,1)]
        slots=db.execute("SELECT slot,generation,native_id,observation,revision,digest FROM ci_concept_reasoning_source WHERE receipt=? ORDER BY slot",(receipt,)).fetchall()
        wire=[]
        for i,(slot,gen,nid,obs,rev,content) in enumerate(slots,1):
            assert slot==i and len(gen)==16 and len(content)==32 and obs>=rev>0
            assert [(s["native_event"],s["source_revision"]) for s in request["utterances"] if s["slot"]==i]==[(nid,rev)]
            wire.append(gen+struct.pack(">QQQQQQ",2,nid,obs,rev,1,1)+content)
        assert hash_fields(b"R2CI-extended-adopt-v1",token,receipt,82,seal,note.encode(),len(wire),*wire)==operation
        final={}
        for tab in ("ci_extended_result_v1","ci_extended_delivery_proof_v1","ci_extended_delivery_source_v1"):
            final[tab],=k.execute(f"SELECT count(*) FROM {tab} WHERE manifest=?",(manifest,)).fetchone()
        assert not final["ci_extended_result_v1"] and not final["ci_extended_delivery_proof_v1"]
        assert model["request"]["options"]["num_ctx"]==8192
        transport=encode([{k:v for k,v in row.items() if k!="request_elapsed_ns"} for row in records])
        return {"receipt":receipt,"operation":operation.hex(),"slots":len(slots),"effective_options":model["request"]["options"],
                "destination":final,"transport_sha256":hashlib.sha256(transport.encode()).hexdigest()}

def verify_archive(archive_path, hash_value, root, entry, donor, pair):
    source=entry/"native/workspace"
    start=boundary(source)
    assert start["projection"]["head"]==9570 and start["verify"]==[(73,0)] and not start["decisions"]
    base=read_native_base(donor)
    assert digest(archive_path)==hash_value
    outputs=[]
    with zipfile.ZipFile(archive_path) as z:
        assert z.testzip() is None
        arms=[f"{i}-{kind}/evidence/" for i,kind in enumerate(("original","cue","cue","original"),1)] if pair else [""]
        for i,prefix in enumerate(arms):
            folder=extract(z,prefix+"native/",root/f"arm-{i+1}")
            result=json.loads((folder/"result.json").read_text())
            stopped=boundary(folder/"workspace")
            assert json.loads(encode(start))==result["before"]
            assert json.loads(encode(stopped))==result["after"]
            assert result["exit_status"]==0
            compare_rows(source,folder/"workspace")
            trace=read_events(folder/"native.log")
            assert json.loads(json.dumps(trace))==json.loads(z.read(prefix+"refresh-readback.json"))
            assert trace["slice_count"]==result["slices"] and trace["requested_pause_ms"]==result["requested_pause_ms"]
            transport=json.loads((folder/"model-transcript.json").read_text())["records"]
            outputs.append({"arm":i+1,"kind":prefix.split("-")[1].split("/")[0] if pair else "original",
                            "native":result,"refresh_units":trace["refresh_units"],"advances":trace["advances"],
                            "ordinary":trace["ordinary"],"earned":trace["earned"],"outcomes":trace["outcomes"],
                            "gate_counts":trace["gate_counts"],"first_ready_ns":trace["first_ready_ns"],
                            "gate_to_ready_ns":trace["first_ready_ns"]-trace["gate"][0][0] if trace["first_ready_ns"] else None,
                            "scopes":trace["scopes"],"projection_delta":projection_suffix(folder/"workspace",start["projection"],stopped["projection"]),
                            "decision":decision(folder/"workspace",transport,base)})
    return outputs

if __name__=="__main__":
    run, pair, initial, donor, out=(Path(p).resolve() for p in sys.argv[1:6])
    run_hash,pair_hash=sys.argv[6:]
    input_root=out/"original"
    assert digest(initial)=="1ed90c74c338648fab32970e818e4c1b86bdc57a5b81916a092e9348120be40f"
    with zipfile.ZipFile(initial) as z:
        assert z.testzip() is None
        extract(z,"native/workspace/",input_root)
    report=dict(original=verify_archive(run,run_hash,out/"original-profile",input_root,donor,False),
                matched=verify_archive(pair,pair_hash,out/"matched",input_root,donor,True))
    (out/"independent-refresh-readback.json").write_text(encode(report)+"\n")
    print(encode({k:[{**row,"scopes":{},"gate_counts":[]} for row in rows] for k,rows in report.items()}))
