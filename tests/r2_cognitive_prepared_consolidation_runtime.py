"""Original episode/receipt publication and independent consolidation ACK."""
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
        with tempfile.TemporaryDirectory(prefix="r2-prepared-consolidation-") as tmp:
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
            def check(mode,job,status,reads=0,follow=1,pending=False,changed=0):
                nonlocal checks
                for db in (*dbs,native):
                    db.commit()
                before=native_bytes(); w=list(work.iterdump()); old=counts()
                p=subprocess.run([binary,str(manifest),str(dirs[0]),*map(str,paths),str(native_path),mode,str(job),str(follow)],capture_output=True,text=True,timeout=20)
                assert p.returncode==0,(journal,mode,job,p.returncode,p.stdout,p.stderr)
                v=tuple(map(int,p.stdout.strip().split(":")))
                assert v[:2]==(status,reads),(journal,mode,job,v,(status,reads))
                assert before==native_bytes() and w==list(work.iterdump())
                assert counts()==tuple(n+changed for n in old),(journal,mode,job,counts(),old,changed)
                if status==0 and mode not in ("recover","raw-write"):
                    assert v[2]>0 and state(job)==(5,1,v[2])
                    identity=queue.execute("SELECT generation,owner,native_id,revision,digest,method FROM ci_job WHERE id=?",(job,)).fetchone()
                    assert source.execute("SELECT episode FROM ci_turn_receipt WHERE generation=? AND owner=? AND native_id=? AND revision=? AND digest=? AND method=?",identity).fetchone()==(v[2],)
                    assert source.execute("SELECT r.generation,r.owner,r.native_id,m.role FROM ci_episode e JOIN ci_ref r ON r.id=e.anchor_ref JOIN ci_member m ON m.episode_id=e.id AND m.ref_id=r.id WHERE e.id=?",(v[2],)).fetchone()==(*identity[:3],1)
                else:
                    assert v[2]==0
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
            check("raw-write",1,-1)
            check("wrong-attempt",1,-1)
            check("source-only-refusal",1,-1)
            check("blocked-queue",1,-1)
            assert state(1)==(2,1,None)
            check("queue-deny",1,4,2,pending=True,changed=1)
            assert state(1)==(2,1,None)
            check("normal",1,0,pending=True)  # replay before any native read, even before mirror delivery
            check("normal",2,3,pending=True)  # no receipt; wait for current cut
            check("recover",1,1,pending=True)
            check("recover",1,3)
            check("normal",1,0)
            check("normal",2,0,2,changed=1)  # existing reference; local-only receipt commit
            check("publish-deny",3,-1,2)
            assert state(3)==(2,1,None)
            check("normal",3,0,2,pending=True,changed=1)
            check("recover",3,1,pending=True)
            check("recover",3,3)
            native.execute("UPDATE r2_log_pending_conversations SET user_text='corrected' WHERE event_id=18")
            check("queue-deny",4,-1,2)
            assert state(4)==(2,1,None) and queue.execute("SELECT count(*) FROM ci_job WHERE native_id=18").fetchone()==(1,)
            check("normal",4,2,2)
            assert state(4)==(4,1,None)
            assert queue.execute("SELECT revision,digest,state FROM ci_job WHERE native_id=18 AND id<>4").fetchone()==(2,fingerprint(18,(*fields[:14],"corrected",fields[15])),1)
            check("stale-admission",4,-1)
            assert state(4)==(4,1,None)
            native.execute("DELETE FROM r2_log_pending_conversations WHERE event_id=21")
            check("normal",5,1,2)
            assert state(5)==(3,1,None)
            native.execute("DELETE FROM r2_log_events WHERE id=24")
            check("normal",6,2,2)
            assert state(6)==(4,1,None)
            native.execute("UPDATE r2_ci_store_identity SET generation=?",(b"z"*16,))
            check("normal",7,2,1)
            assert state(7)==(4,1,None)
            native.execute("UPDATE r2_ci_store_identity SET generation=?",(GEN,))
            native.execute("ALTER TABLE r2_log_conversations RENAME TO unavailable")
            check("normal",8,1,1)
            assert state(8)==(3,1,None)
            native.execute("ALTER TABLE unavailable RENAME TO r2_log_conversations")
            check("project-deny",9,4,2,pending=True)
            assert state(9)==(2,1,None)
            check("normal",9,3,pending=True)
            check("recover",9,1,pending=True)
            check("recover",9,3)
            check("normal",9,0,2,pending=True,changed=1)
            check("recover",9,1,pending=True)
            check("recover",9,3)
            native.execute("UPDATE r2_log_pending_conversations SET user_text='new text' WHERE event_id=9")
            check("normal",1,0)
            native.execute("DELETE FROM r2_log_pending_conversations WHERE event_id=36")
            check("normal",10,2,2,follow=0)
            assert state(10)==(4,1,None)
            native.execute("UPDATE r2_log_pending_conversations SET user_text='new text' WHERE event_id=39")
            check("normal",11,2,2,follow=0)
            assert state(11)==(4,1,None) and queue.execute("SELECT count(*) FROM ci_job WHERE native_id=39").fetchone()==(1,)
            for db in (*dbs,native):
                db.close()
    print(f"prepared consolidation processing: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
