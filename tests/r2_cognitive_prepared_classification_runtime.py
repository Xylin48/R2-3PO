"""Full-clone reasoning delivery using the original production C semantics.

Seed with cognitive_extended_semantic_runtime --seed-compatibility DIR 1.
Compile cognitive_prepared_classification_runtime.c with the full repository
include graph. This driver never writes the supplied original seed files.
"""
import argparse
from contextlib import closing
import hashlib
from pathlib import Path
import sqlite3
import subprocess
import tempfile

from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role, MANIFEST
from r2_cognitive_prepared_role_runtime import CURSORS
from r2_cognitive_prepared_cut_runtime import rows_hash, schema_hash, E, G, O, R, RECEIPT, digest


def clone(original, destination):
    with closing(sqlite3.connect(original.resolve().as_uri()+"?mode=ro",uri=True)) as src, closing(sqlite3.connect(destination)) as dst:
        src.backup(dst)


def run(binary,index,queue_seed,work_seed,native_seed):
    checks=0
    for journal in ("DELETE","WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-classification-") as directory:
            root=Path(directory);split=root/"split";native_dir=root/"native";native_dir.mkdir()
            delivery=enroll_index(split,assemble_index(index,split))
            work_path=root/"workspace.db";queue_path=root/"queue.db";native_path=native_dir/"native.db"
            for original,copy in ((work_seed,work_path),(queue_seed,queue_path),(native_seed,native_path)):
                clone(original,copy)
            witness=b"R2CISET1"+b"".join(delivery.identity()[:4])
            marker=native_dir/".r2-cognitive-set-v1";marker.write_bytes(witness)
            manifest=split/MANIFEST
            with (closing(open_role(split,"episodic")) as source,closing(open_role(split,"knowledge")) as target,
                  closing(sqlite3.connect(work_path)) as work,closing(sqlite3.connect(queue_path)) as queue,
                  closing(sqlite3.connect(native_path)) as native):
                dbs=(source,target,work,queue)
                for db in (*dbs,native): db.execute(f"PRAGMA journal_mode={journal}")
                quota=work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
                args=[binary,str(manifest),str(native_dir),str(work_path),str(queue_path),str(split/"episodic.db"),str(split/"knowledge.db"),str(native_path)]
                schema=schema_hash(source);base=rows_hash(source,schema)
                def native_bytes():
                    return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None for p in (native_path,Path(str(native_path)+"-wal")))
                def call(mode,id):
                    for db in (*dbs,native): db.commit()
                    before=native_bytes();config=marker.read_bytes(),manifest.read_bytes()
                    p=subprocess.run([*args,mode,str(id),*map(str,quota)],capture_output=True,text=True,timeout=90)
                    assert p.returncode==0,(journal,mode,id,p.returncode,p.stdout,p.stderr)
                    assert before==native_bytes() and config==(marker.read_bytes(),manifest.read_bytes())
                    return p.stdout.strip()
                def stage():
                    review=bytes.fromhex(call("review",1))
                    observations=list(source.execute("SELECT generation,native_id,observation,revision,digest FROM ci_source_revision WHERE owner=2 AND native_id IN(3,4) ORDER BY native_id"))
                    assert len(observations)==2 and len(review)==32
                    thread,version=work.execute("SELECT thread,max(version)+1 FROM ci_concept_checkpoint GROUP BY thread ORDER BY thread LIMIT 1").fetchone()
                    work.execute("INSERT INTO ci_concept_checkpoint VALUES(?,?,1,?,?,1,?)",(thread,version,*delivery.identity()[2:4],review))
                    receipt=work.execute("INSERT INTO ci_concept_reasoning(thread,version,wait,note,polarity,generation,native_id,observation,revision,digest,quote_offset,quote_length,status) VALUES(?,?,0,'fixture retained classification',-1,?,?,?,?,?,0,7,1)",(thread,version,*observations[0])).lastrowid
                    work.executemany("INSERT INTO ci_concept_reasoning_source VALUES(?,?,?,?,?,?,?)",[(receipt,slot,*value) for slot,value in enumerate(observations,1)])
                    work.commit();return receipt
                def check(mode,receipt,status,state,reads,stored,count):
                    nonlocal checks
                    v=tuple(map(int,call(mode,receipt).split(":")))
                    assert v==(status,receipt,state,reads),(journal,mode,v,(status,receipt,state,reads))
                    assert work.execute("SELECT status FROM ci_concept_reasoning WHERE id=?",(receipt,)).fetchone()==(stored,)
                    assert target.execute("SELECT count(*) FROM ci_candidate_evidence WHERE candidate=1 AND polarity=-1").fetchone()==(count,)
                    head,n=source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone()
                    assert head==n and source.execute(f"SELECT count(*) FROM {O}").fetchone()==(0,)
                    seals={0:base};tail=0
                    for first,last,seal in source.execute(f"SELECT first,last,digest FROM {G} ORDER BY first"):
                        assert first==tail+1
                        events=source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence",(first,last)).fetchall()
                        spans=source.execute(f"SELECT first,last FROM {R} WHERE first BETWEEN ? AND ? ORDER BY first",(first,last)).fetchall()
                        assert seal==digest(events,spans);tail=last;seals[last]=seal
                    assert tail==head
                    for i,db in enumerate((source,target)):
                        assert db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone()==(head,seals[head])
                    assert rows_hash(source,schema)==rows_hash(target,schema)
                    tail=0
                    for first,last,prior,seal in target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first"):
                        assert (first,prior,seal)==(tail+1,seals[tail],seals[last]);tail=last
                    assert tail==head
                    for db in dbs: db.execute("BEGIN IMMEDIATE");db.rollback()
                    checks+=1
                before=target.execute("SELECT count(*) FROM ci_candidate_evidence WHERE candidate=1 AND polarity=-1").fetchone()[0]
                old=stage()
                retained=[list(db.iterdump()) for db in dbs]
                check("recover-next",old,4,1,0,1,before)
                assert retained==[list(db.iterdump()) for db in dbs]
                assert native.execute("UPDATE r2_log_pending_conversations SET user_text='changed unclassified fixture input' WHERE event_id=4").rowcount==1
                check("normal",old,1,3,4,3,before)
                pending=stage()
                check("publish-deny",pending,-1,1,4,1,before)
                check("ack-deny",pending,4,1,4,1,before+1)
                assert native.execute("UPDATE r2_log_pending_conversations SET user_text='changed historical classified input' WHERE event_id=3").rowcount==1
                check("normal",pending,1,2,0,2,before+1)
                check("normal",pending,1,2,0,2,before+1)
    print(f"full prepared classification delivery: {checks}/{checks} passed")


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("binary")
    for name in ("index","queue","workspace","native"):
        parser.add_argument(f"--prepared-{name}",required=True,type=Path)
    a=parser.parse_args()
    run(a.binary,a.prepared_index,a.prepared_queue,a.prepared_workspace,a.prepared_native)
