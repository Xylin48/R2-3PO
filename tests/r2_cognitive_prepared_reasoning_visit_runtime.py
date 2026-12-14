"""Independent finite receipt rounds across prepared and legacy selection."""
from pathlib import Path
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_aux_binding_runtime import prepare_aux
from r2_cognitive_prepared_role_runtime import TOKENS,CURSORS
from r2_cognitive_prepared_cut_runtime import E,G,RECEIPT,digest,image


def run(binary,aux,formation):
    checks=0
    for journal in ("DELETE","WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-reason-visit-") as tmp:
            dirs,paths,dbs,manifest,marker,base,_=prepare_aux(aux,formation,Path(tmp),journal)
            work,queue,source,target=dbs
            work.executescript("""
                CREATE TABLE ci_concept_reasoning(id INTEGER PRIMARY KEY,status INTEGER,payload BLOB);
                CREATE TABLE ci_concept_knowledge_intent(receipt INTEGER PRIMARY KEY,state INTEGER,payload BLOB);
                INSERT INTO ci_concept_reasoning VALUES(1,1,NULL),(3,2,NULL),(5,1,NULL),(8,0,NULL);
                INSERT INTO ci_concept_knowledge_intent VALUES(3,1,NULL),(8,1,NULL),(11,1,NULL);
            """)
            cursors={1:(0,0),2:(0,0)}
            def check(kind,expected,mode="normal",at=None):
                nonlocal checks
                for db in dbs: db.commit()
                before=[list(db.iterdump()) for db in dbs]
                config=marker.read_bytes(),manifest.read_bytes()
                args=[binary,str(manifest),str(dirs[0]),*map(str,paths),mode,str(kind),*map(str,cursors.get(kind,(0,0)) if at is None else at)]
                p=subprocess.run(args,capture_output=True,text=True,timeout=15)
                assert p.returncode==0 and tuple(map(int,p.stdout.strip().split(":")))==expected,(journal,mode,kind,p.returncode,p.stdout,p.stderr,expected)
                assert before==[list(db.iterdump()) for db in dbs] and config==(marker.read_bytes(),manifest.read_bytes())
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE");db.rollback()
                if at is None and kind in cursors: cursors[kind]=expected[1:3]
                checks+=1
            check(0,(-1,0,0,0,0))
            check(1,(-1,5,4,0,0),at=(5,4))
            check(1,(-1,-1,0,0,0),at=(-1,0))
            check(1,(2,0,0,0,1),"yield1")
            check(1,(2,0,0,0,2),"yield2")
            check(1,(1,1,8,1,0),"legacy",at=(0,0))
            check(1,(1,1,8,1,2))
            check(2,(1,3,8,3,2))
            # Payload null/corrupt is deliberately ignored by identity selection.
            work.execute("UPDATE ci_concept_reasoning SET payload=x'ff' WHERE id=5")
            work.execute("INSERT INTO ci_concept_reasoning VALUES(11,1,NULL)")
            check(1,(1,5,8,5,0),"legacy",at=(1,8))
            check(1,(1,5,8,5,2))
            check(2,(2,3,8,0,2),"yield2")
            check(2,(1,8,8,8,2))
            check(1,(0,0,0,0,2))
            check(2,(0,0,0,0,2))
            work.execute("UPDATE ci_concept_reasoning SET status=2 WHERE id=1")
            work.execute("UPDATE ci_concept_knowledge_intent SET state=2 WHERE receipt=3")
            check(1,(1,5,11,5,2))
            check(2,(1,8,11,8,2))
            check(1,(1,11,11,11,2))
            check(2,(1,11,11,11,2))
            check(1,(0,0,0,0,2))
            check(2,(0,0,0,0,2))
            check(1,(-1,0,0,0,1),"busy-source")
            work.execute("ALTER TABLE ci_concept_knowledge_intent RENAME TO unavailable")
            check(2,(-1,0,0,0,1))
            work.execute("ALTER TABLE unavailable RENAME TO ci_concept_knowledge_intent")
            check(2,(1,8,11,8,2))
            token=("blob",TOKENS[0].hex().upper())
            owner=lambda n:image(("integer",2),("integer",n),("integer",1),token)
            event=(1,"ci_owner_probe","update",owner(1),owner(2));seal=digest([event],())
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)",event)
            source.execute(f"INSERT INTO {G} VALUES(1,1,?)",(seal,))
            source.execute("UPDATE ci_owner_probe SET observation=2")
            check(1,(3,0,0,0,1));check(2,(3,8,11,0,1))
            target.execute("UPDATE ci_owner_probe SET observation=2")
            target.execute(f"INSERT INTO {RECEIPT} VALUES(1,1,?,?)",(base,seal))
            target.execute(f"UPDATE {CURSORS[1]} SET after_id=1,digest=?",(seal,))
            check(1,(3,0,0,0,1));check(2,(3,8,11,0,1))
            source.execute(f"UPDATE {CURSORS[0]} SET after_id=1,digest=?",(seal,))
            check(1,(1,5,11,5,2));check(2,(1,11,11,11,2))
            for db in dbs: db.close()
    print(f"prepared reasoning visits: {checks}/{checks} passed")


if __name__=="__main__":
    run(*sys.argv[1:])
