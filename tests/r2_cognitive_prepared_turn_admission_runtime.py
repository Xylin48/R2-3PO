"""Actual native bounded turn scan and idempotent prepared queue admission."""
import hashlib
import json
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_aux_binding_runtime import prepare_aux
from r2_cognitive_prepared_native_evidence_runtime import seed_native, GEN
from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, CURSORS, guard
from r2_cognitive_prepared_cut_runtime import TABLES, schema_hash, rows_hash, E, G, O, R, RECEIPT, digest
from r2_cognitive_prepared_source_runtime import capture


def fingerprint(native_id, fields):
    def u64(n):
        return struct.pack(">Q", n & ((1 << 64)-1))
    h = hashlib.sha256(u64(1)+GEN+u64(2)+u64(native_id)+u64(len(fields)))
    for value in fields:
        if value is None:
            h.update(u64(0))
        elif type(value) is int:
            h.update(u64(1)+u64(value))
        elif type(value) is float:
            h.update(u64(2)+struct.pack(">d",value))
        else:
            data = value.encode("utf-8") if type(value) is str else value
            h.update(u64(3 if type(value) is str else 4)+u64(len(data))+data)
    return h.digest()


def run(binary, aux, formation, lane):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-turn-admission-") as tmp:
            root = Path(tmp)
            dirs, paths, dbs, manifest, marker, _, _ = prepare_aux(aux, formation, root, journal)
            work, queue, source, target = dbs
            native_path = dirs[0]/"native.db"
            native = sqlite3.connect(native_path)
            fields = seed_native(native,journal)[2]
            for id in (-1,1,3,5,7):
                native.execute("INSERT INTO r2_log_events SELECT ?,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9",(id,))
            native.execute("UPDATE r2_log_events SET event_type='other' WHERE id=1")
            native.execute("INSERT INTO r2_log_pending_conversations VALUES(3,'fixture user','fixture reply')")
            native.execute("INSERT INTO r2_log_pending_conversations VALUES(7,'fixture user','fixture reply')")
            native.execute("UPDATE r2_log_events SET details=zeroblob(8388608) WHERE id=7")
            queue.execute("DELETE FROM ci_job")
            source.executescript("DELETE FROM ci_turn_receipt;DELETE FROM ci_member;DELETE FROM ci_episode;")
            with sqlite3.connect(root/"original.db") as template:
                definitions = [template.execute("SELECT sql FROM sqlite_schema WHERE name=?",(name,)).fetchone()[0] for name in TABLES]
            for i,db in enumerate((source,target)):
                for name,ddl in zip(TABLES,definitions):
                    db.execute(f"DROP TABLE {name}")
                    db.execute(ddl)
                if i:
                    for name in TABLES:
                        for action in ("INSERT","UPDATE","DELETE"):
                            db.execute(guard(name,action))
            capture(source)
            source.executescript("""
                CREATE TRIGGER main.ci_change_owner_insert AFTER INSERT ON ci_owner_probe BEGIN INSERT INTO ci_change(owner) VALUES(new.owner); END;
                CREATE TRIGGER main.ci_change_owner_update AFTER UPDATE ON ci_owner_probe WHEN old.status IS NOT new.status OR old.generation IS NOT new.generation BEGIN INSERT INTO ci_change(owner) VALUES(new.owner); END;
                CREATE TRIGGER main.ci_change_record_insert AFTER INSERT ON ci_source_revision BEGIN INSERT INTO ci_change(owner,generation,native_id) VALUES(new.owner,new.generation,new.native_id); END;
                CREATE TRIGGER main.ci_change_record_update AFTER UPDATE ON ci_source_revision WHEN old.status IS NOT new.status OR old.revision IS NOT new.revision OR old.digest IS NOT new.digest BEGIN INSERT INTO ci_change(owner,generation,native_id) VALUES(new.owner,new.generation,new.native_id); END;
            """)
            scan_template=root/"scan-template.db"
            subprocess.run([binary,"seed-scan",str(scan_template)],check=True)
            with sqlite3.connect(scan_template) as template:
                for sql, in template.execute("SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL AND tbl_name GLOB 'ci_turn_scan*' ORDER BY CASE type WHEN 'table' THEN 0 ELSE 1 END,rowid"):
                    source.execute(sql)
            template.close()
            schema,base = schema_hash(source),rows_hash(source,schema_hash(source))
            assert schema==schema_hash(target) and base==rows_hash(target,schema)
            record = {"format":3,"placement":PLACEMENT.hex(),"delivery":[v.hex() for v in (*TOKENS,schema,base)],"catalogs":{name:catalog(db).hex() for name,db in zip(("episodic","knowledge"),(source,target))}}
            manifest.write_text(json.dumps(record,sort_keys=True)+"\n",encoding="ascii")
            for i,db in enumerate((source,target)):
                db.execute(f"UPDATE {CURSORS[i]} SET schema_hash=?,base_hash=?,digest=?",(schema,base,base))
            def native_bytes():
                return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None for p in (native_path,Path(str(native_path)+"-wal")))
            def counts():
                return tuple(source.execute(f"SELECT count(*) FROM {t}").fetchone()[0] for t in ("ci_episode","ci_member","ci_turn_receipt"))
            def state(job):
                return queue.execute("SELECT state,attempt,episode FROM ci_job WHERE id=?",(job,)).fetchone()
            def check(mode,id,expected,cut,pending=False,job_count=0,exe=None):
                nonlocal checks
                for db in (*dbs,native):
                    db.commit()
                before=native_bytes(); w=list(work.iterdump())
                args=[str(manifest),str(dirs[0]),*map(str,paths),str(native_path)]
                if exe is None:
                    args+=[mode,str(id)]
                else:
                    args+=['0']*9+['normal','0']
                p=subprocess.run([exe or binary,*args],capture_output=True,text=True,timeout=20)
                assert p.returncode==0,(journal,mode,id,p.returncode,p.stdout,p.stderr)
                v=tuple(map(int,p.stdout.strip().split(":")))
                assert (v if exe is None else v[:9])==expected,(journal,mode,v,expected,p.stderr)
                assert before==native_bytes() and w==list(work.iterdump())
                assert source.execute("SELECT id,after_id,through_id,done FROM ci_turn_scan ORDER BY id").fetchall()==cut
                assert queue.execute("SELECT count(*) FROM ci_job").fetchone()==(job_count,)
                head,count=source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone()
                assert head==count and source.execute(f"SELECT count(*) FROM {O}").fetchone()==(0,)
                seals={0:base};tail=0
                for first,last,seal in source.execute(f"SELECT first,last,digest FROM {G} ORDER BY first"):
                    assert first==tail+1
                    events=source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence",(first,last)).fetchall()
                    spans=source.execute(f"SELECT first,last FROM {R} WHERE first BETWEEN ? AND ? ORDER BY first",(first,last)).fetchall()
                    assert seal==digest(events,spans)
                    tail=last;seals[last]=seal
                assert tail==head
                cuts=[]
                for i,db in enumerate((source,target)):
                    pos,seal=db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone()
                    assert seal==seals[pos];cuts.append(pos)
                if pending:
                    assert cuts[0]<head and cuts[0]<=cuts[1]<=head
                else:
                    assert cuts==[head,head] and rows_hash(source,schema)==rows_hash(target,schema)
                tail=0
                for first,last,prior,seal in target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first"):
                    assert (first,prior,seal)==(tail+1,seals[tail],seals[last]);tail=last
                assert tail==cuts[1]
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE");db.rollback()
                checks+=1
                return v
            def want(status,reads=0,scan=0,job=0,next=0,gap=0,done=0,checkpoint=0,revision=0):
                return status,reads,scan,job,next,gap,done,checkpoint,revision
            def cut(after,through=9,done=0):
                return [(1,after,through,done)]
            def jobs():
                return queue.execute("SELECT id,native_id,revision,digest,state,attempt,episode FROM ci_job ORDER BY id").fetchall()
            check("raw",0,want(-1),[])
            check("begin-deny",0,want(-1),[])
            # Even a resealed catalog cannot give a scan trigger permission
            # to change a canonical observation or a journal row.
            source.execute("CREATE TRIGGER ci_scan_extra AFTER INSERT ON ci_turn_scan BEGIN INSERT INTO ci_change(owner) VALUES(2); END")
            record["catalogs"]["episodic"]=catalog(source).hex()
            manifest.write_text(json.dumps(record,sort_keys=True)+"\n",encoding="ascii")
            check("begin",0,want(-1),[])
            assert source.execute("SELECT count(*) FROM ci_change").fetchone()==(3,)
            source.execute("DROP TRIGGER ci_scan_extra")
            record["catalogs"]["episodic"]=catalog(source).hex()
            manifest.write_text(json.dumps(record,sort_keys=True)+"\n",encoding="ascii")
            check("begin",0,want(0,scan=1),cut(0))
            assert source.execute("SELECT queue FROM ci_turn_scan_queue").fetchone()==(TOKENS[1],)
            retained=[list(db.iterdump()) for db in dbs]
            check("admit-queue-release",3,want(4),cut(0))
            for mode in ("scan-queue-release","scan-open-release","scan-read-release"):
                check(mode,1,want(2),cut(0))
            assert retained==[list(db.iterdump()) for db in dbs]
            native.execute("INSERT INTO r2_log_events SELECT 12,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9")
            native.execute("INSERT INTO r2_log_pending_conversations VALUES(12,'fixture user','fixture reply')")
            check("step",1,want(0,1,next=1,checkpoint=1),cut(1))
            check("queue-deny",1,want(-1,3),cut(1))
            check("checkpoint-deny",1,want(2,3,job=3,next=3,revision=1),cut(1),job_count=1)
            check("step",1,want(0,3,job=3,next=3,checkpoint=1,revision=1),cut(3),job_count=1)
            assert jobs()==[(3,3,1,fingerprint(3,fields),1,0,None)]
            check("step",1,want(0,1,next=5,gap=5,checkpoint=1),cut(5),job_count=1)
            check("step",1,want(0,1,next=7,gap=7,checkpoint=1),cut(7),job_count=1)
            assert source.execute("SELECT native_id,reason,repaired_job FROM ci_turn_scan_gap ORDER BY native_id").fetchall()==[(5,1,None),(7,1,None)]
            check("project-deny",1,want(2,3),cut(7),pending=True,job_count=1)
            check("step",1,want(2),cut(7),pending=True,job_count=1)
            check("recover",1,want(1),cut(7),pending=True,job_count=1)
            check("recover",1,want(3),cut(7),job_count=1)
            check("step",1,want(1,3,job=4,next=9,done=1,checkpoint=1,revision=1),cut(9,done=1),job_count=2)
            check("step",1,want(1),cut(9,done=1),job_count=2)
            check("admit",9,want(0,2,job=4,revision=1),cut(9,done=1),job_count=2)
            native.execute("UPDATE r2_log_pending_conversations SET user_text='corrected' WHERE event_id=9")
            check("admit",9,want(0,2,job=5,revision=2),cut(9,done=1),job_count=3)
            check("admit",5,want(3,2),cut(9,done=1),job_count=3)
            check("admit",999,want(2,2),cut(9,done=1),job_count=3)
            native.execute("UPDATE r2_ci_store_identity SET generation=?",(b'z'*16,))
            check("admit",12,want(2,1),cut(9,done=1),job_count=3)
            native.execute("UPDATE r2_ci_store_identity SET generation=?",(GEN,))
            assert source.execute("SELECT count(*) FROM ci_episode").fetchone()==(0,)
            # Real scan-admitted job, not fixture-seeded claim, enters 870v lane.
            check("lane",0,(1,3,1,1,0,0,0,6,2),cut(9,done=1),pending=True,job_count=3,exe=lane)
            assert queue.execute("SELECT state,attempt,episode FROM ci_job WHERE id=3").fetchone()==(5,1,6)
            check("recover",1,want(1),cut(9,done=1),pending=True,job_count=3)
            check("recover",1,want(3),cut(9,done=1),job_count=3)
            check("admit",3,want(0,2,job=3,revision=1),cut(9,done=1),job_count=3)
            assert source.execute("SELECT count(*) FROM ci_episode").fetchone()==(1,)
            for db in (*dbs,native):
                db.close()
    print(f"prepared turn admission: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
