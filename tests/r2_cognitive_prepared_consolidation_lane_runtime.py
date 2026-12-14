"""Prepared consolidation lane, original finite selection and exact claim ownership."""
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


def run(binary, aux, formation):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-job-lane-") as tmp:
            root = Path(tmp)
            dirs, paths, dbs, manifest, marker, _, _ = prepare_aux(aux, formation, root, journal)
            work, queue, source, target = dbs
            native_path = dirs[0]/"native.db"
            native = sqlite3.connect(native_path)
            fields = seed_native(native,journal)[2]
            native_ids = (9,12,15,18,21,24,27,30,33,36,39)
            for id in native_ids[1:]:
                native.execute("INSERT INTO r2_log_events SELECT ?,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9",(id,))
                native.execute("INSERT INTO r2_log_pending_conversations VALUES(?,'fixture user','fixture reply')",(id,))
            queue.execute("DELETE FROM ci_job")
            source.executescript("DELETE FROM ci_turn_receipt;DELETE FROM ci_member;DELETE FROM ci_episode;")
            with sqlite3.connect(root/"original.db") as template:
                definitions = [template.execute("SELECT sql FROM sqlite_schema WHERE name=?",(name,)).fetchone()[0] for name in TABLES]
            for i,db in enumerate((source,target)):
                for name,ddl in zip(TABLES,definitions):
                    db.execute(f"DROP TABLE {name}")
                    db.execute(ddl)
                db.execute("INSERT INTO ci_ref VALUES(1,?,2,12)",(GEN,))
                db.execute("INSERT INTO ci_owner_probe VALUES(2,1,1,?)",(GEN,))
                for id in native_ids:
                    db.execute("INSERT INTO ci_source_revision VALUES(?,2,?,1,1,1,1,1,?)",(GEN,id,fingerprint(id,fields)))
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
            for job,id in enumerate(native_ids,1):
                queue.execute("INSERT INTO ci_job(id,generation,owner,native_id,revision,digest,observation,method,state,attempt,episode) VALUES(?,?,2,?,1,?,1,1,2,1,NULL)",(job,GEN,id,fingerprint(id,fields)))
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
            cursor=(0,0,0,0,0,0,0,0)
            def reset():
                nonlocal cursor
                cursor=(0,0,0,0,0,0,0,0)
            def check(expected,mode="normal",arg=0,retry=0,pending=False,save=True,at=None):
                nonlocal cursor,checks
                for db in (*dbs,native):
                    db.commit()
                before=native_bytes(); w=list(work.iterdump())
                prior=cursor if at is None else at
                p=subprocess.run([binary,str(manifest),str(dirs[0]),*map(str,paths),str(native_path),str(retry),*map(str,prior),mode,str(arg)],capture_output=True,text=True,timeout=20)
                assert p.returncode==0,(journal,mode,p.returncode,p.stdout,p.stderr)
                v=tuple(map(int,p.stdout.strip().split(":")))
                assert v[:9]==expected,(journal,mode,v,expected)
                if save: cursor=v[9:]
                assert before==native_bytes() and w==list(work.iterdump())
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
                    cut,seal=db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone()
                    assert seal==seals[cut];cuts.append(cut)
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
            def want(status,selected=0,kind=0,claimed=0,released=0,processed=0,delivery=0,episode=0,reads=0):
                return status,selected,kind,claimed,released,processed,delivery,episode,reads
            queue.execute("UPDATE ci_job SET state=4")
            check(want(0))
            reset()
            queue.execute("UPDATE ci_job SET state=1,attempt=0 WHERE id IN(1,2)")
            queue.execute("UPDATE ci_job SET observation=1.5 WHERE id=1")
            queue.execute("UPDATE ci_job SET state=2 WHERE id IN(4,5)")
            queue.execute("INSERT INTO ci_job_claim_owner VALUES(4,1,?),(5,1,?)",(b'f'*16,b'k'*16))
            check(want(2),"yield",1);assert cursor==(0,)*8
            check(want(2),"yield",2);assert cursor==(0,)*8
            check(want(-2),"select-recover",1);assert cursor==(0,)*8
            check(want(3),"recover-select",2);assert cursor==(0,)*8
            check(want(-1,1,1));assert state(1)==(1,0,None)
            saved=cursor
            check(want(3,4,2),"recover-claimed-read",3);assert cursor==saved
            check(want(0,4,2));assert state(4)==(2,1,None)
            check(want(1,2,1,1,episode=6,reads=2));assert state(2)==(5,1,6)
            check(want(1,5,2,released=1));assert state(5)==(3,1,None)
            assert queue.execute("SELECT attempt,owner FROM ci_job_claim_owner WHERE job=2").fetchone()==(1,b'k'*16)
            # Verify refused release of an already completed operation and foreign claims.
            check(want(-1),"release",2,save=False)
            check(want(0),"release",4,save=False)
            # New pending job: claim commit denial leaves both attempt and owner unchanged.
            queue.execute("UPDATE ci_job SET state=4 WHERE id=1")
            queue.execute("UPDATE ci_job SET state=1,attempt=0 WHERE id=3")
            reset()
            check(want(-1,3,1),"deny",1)
            assert state(3)==(1,0,None) and queue.execute("SELECT count(*) FROM ci_job_claim_owner WHERE job=3").fetchone()==(0,)
            reset()
            queue.execute("CREATE TABLE sideeffect(value INTEGER)")
            queue.execute("CREATE TRIGGER extra_claim AFTER UPDATE ON ci_job BEGIN INSERT INTO sideeffect VALUES(1); END")
            check(want(-1,3,1))
            assert state(3)==(1,0,None) and queue.execute("SELECT count(*) FROM sideeffect").fetchone()==(0,)
            queue.execute("DROP TRIGGER extra_claim")
            reset()
            check(want(2,3,1,1),"yield",3)
            assert state(3)==(2,1,None)
            # Use exact same owner, no receipt, and release the abandoned attempt.
            check(want(1),"release",3,save=False)
            assert state(3)==(3,1,None)
            reset()
            # Due deferred retry gets one opportunity and increments the real attempt.
            check(want(3,3,3,1,processed=4,reads=2),"deny",2,retry=1,pending=True)
            assert state(3)==(2,2,None)
            assert queue.execute("SELECT attempt,owner FROM ci_job_claim_owner WHERE job=3").fetchone()==(2,b'k'*16)
            assert cursor[-1]==7
            # Projection recovery units do not advance selection or retry pacing.
            saved=cursor
            check(want(1,delivery=1),retry=1,pending=True);assert cursor==saved
            check(want(1,delivery=3),retry=1);assert cursor==saved
            # Exact receipt replay is independent of the original owner token.
            queue.execute("UPDATE ci_job_claim_owner SET owner=? WHERE job=3",(b'f'*16,))
            reset()
            check(want(1,3,2,episode=7))
            assert state(3)==(5,2,7) and counts()==(2,2,2)
            check(want(-1),"wrong-target",save=False)
            # Pure identity visits: frozen pending bound excludes an appended job.
            queue.execute("UPDATE ci_job SET state=1 WHERE id IN(7,8)")
            reset()
            check(want(1,7,1),"select");assert cursor[1:3]==(7,8)
            queue.execute("UPDATE ci_job SET state=1 WHERE id=9")
            check(want(1,4,2),"select")
            check(want(1,8,1),"select");assert cursor[1:3]==(0,0)
            # Paced deferred lane; no retry every tick under backlog.
            reset()
            check(want(1,5,3),"select",retry=1);assert cursor[-1]==7
            # Explicit sequence below tests all seven intervening visits.
            for id,kind in ((7,1),(4,2),(8,1),(4,2),(9,1),(4,2),(7,1)):
                check(want(1,id,kind),"select",retry=1)
            assert cursor[-1]==0
            check(want(1,5,3),"select",retry=1);assert cursor[-1]==7
            for db in (*dbs,native):
                db.close()
    print(f"prepared consolidation lane: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
