"""Workspace ACK ownership using two fixture semantic receipt callbacks."""
from pathlib import Path
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_aux_binding_runtime import prepare_aux
from r2_cognitive_prepared_role_runtime import TOKENS, CURSORS
from r2_cognitive_prepared_cut_runtime import E, G, RECEIPT, digest, image


def run(binary, aux, formation):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-reason-ack-") as tmp:
            dirs, paths, dbs, manifest, marker, base, seal_catalog = prepare_aux(aux, formation, Path(tmp), journal)
            work, queue, source, target = dbs
            work.executescript("""
                CREATE TABLE ci_concept_reasoning(id INTEGER PRIMARY KEY,observation INTEGER,status INTEGER);
                CREATE TABLE ci_concept_knowledge_intent(receipt INTEGER PRIMARY KEY,observation INTEGER,state INTEGER);
                INSERT INTO ci_concept_reasoning VALUES(1,3,1),(2,3,1);
                INSERT INTO ci_concept_knowledge_intent VALUES(1,3,1),(2,3,1);
                CREATE TABLE sideeffect(value INTEGER);
                -- Empty membership for this ownership-only fixture. The separate
                -- ACK audit fixture exercises actual trigger side effects.
                CREATE TABLE ci_extended_assessment(receipt INTEGER UNIQUE,thread INTEGER);
                CREATE TABLE ci_extended_synthesis(receipt INTEGER UNIQUE,thread INTEGER);
                CREATE TABLE ci_extended_deferred_v1(receipt INTEGER UNIQUE,thread INTEGER);
                CREATE TABLE ci_extended_audit_epoch(scope INTEGER PRIMARY KEY,serial INTEGER NOT NULL);
            """)
            target.execute("CREATE TABLE ci_test_reason_result(kind INTEGER,receipt INTEGER,workspace BLOB,target BLOB,journal BLOB,observation INTEGER,PRIMARY KEY(kind,receipt))")
            seal_catalog()
            def check(mode, kind, expected, changed=False):
                nonlocal checks
                for db in dbs:
                    db.commit()
                before = [list(db.iterdump()) for db in dbs]
                config = marker.read_bytes(), manifest.read_bytes()
                p = subprocess.run([binary, str(manifest), str(dirs[0]), *map(str, paths), mode, str(kind)], capture_output=True, text=True, timeout=15)
                assert p.returncode == 0 and tuple(map(int, p.stdout.strip().split(":"))) == expected, (journal,mode,kind,p.returncode,p.stdout,p.stderr,expected)
                after = [list(db.iterdump()) for db in dbs]
                assert before[1:] == after[1:]
                if changed:
                    old_line = "INSERT INTO \"ci_concept_reasoning\" VALUES(1,3,1);" if kind == 1 else "INSERT INTO \"ci_concept_knowledge_intent\" VALUES(1,3,1);"
                    new_line = old_line.replace("(1,3,1)","(1,3,2)")
                    assert [new_line if line==old_line else line for line in before[0]] == after[0]
                else:
                    assert before[0] == after[0]
                assert config == (marker.read_bytes(), manifest.read_bytes())
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE"); db.rollback()
                checks += 1
            check("normal", 0, (-1,0))
            for kind,table,col in ((1,"ci_concept_reasoning","status"),(2,"ci_concept_knowledge_intent","state")):
                check("normal",kind,(0,1))
                check("repeat-none",kind,(0,2))
                check("write-no-result",kind,(-1,1))
                check("missing-receipt",kind,(-1,0))
                check("accept-pending",kind,(-1,1))
                check("wrong-row",kind,(-1,1))
                work.execute(f"UPDATE {table} SET {col}=3 WHERE {col}=1")
                check("normal",kind,(-1,0))
                work.execute(f"UPDATE {table} SET {col}=1 WHERE {col}=3")
                work.execute("ALTER TABLE ci_extended_assessment RENAME TO unavailable")
                check("normal",kind,(-1,0))
                work.execute("ALTER TABLE unavailable RENAME TO ci_extended_assessment")
                target.execute("INSERT INTO ci_test_reason_result VALUES(?,1,?,?,?,3)",(kind,TOKENS[0],TOKENS[2],TOKENS[3]))
                for mode in ("deny-knowledge","deny-meta","deny-delivery","deny-commit","deny-pragma","deny-cross","multi","deny"):
                    check(mode,kind,(-1,1))
                check("busy-source",kind,(-1,0))
                check("busy-work",kind,(-1,0))
                work.execute(f"CREATE TRIGGER extra_ack AFTER UPDATE ON {table} BEGIN INSERT INTO sideeffect VALUES(1); END")
                check("normal",kind,(-1,1))
                work.execute("DROP TRIGGER extra_ack")
                target.execute("UPDATE ci_test_reason_result SET workspace=? WHERE kind=?",(b"z"*16,kind))
                check("normal",kind,(0,1))
                target.execute("UPDATE ci_test_reason_result SET workspace=? WHERE kind=?",(TOKENS[0],kind))
                work.execute(f"UPDATE {table} SET observation=4 WHERE observation=3 AND {col}=1")
                check("normal",kind,(-1,1))
                work.execute(f"UPDATE {table} SET observation=3 WHERE observation=4")
                check("repeat-committed",kind,(1,2),changed=True)
                check("normal",kind,(1,1))
                check("no-result-applied",kind,(-1,1))
            # No disposition can acknowledge an unconfirmed knowledge cut.
            token=("blob",TOKENS[0].hex().upper())
            owner=lambda n:image(("integer",2),("integer",n),("integer",1),token)
            event=(1,"ci_owner_probe","update",owner(1),owner(2))
            group=digest([event],())
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)",event)
            source.execute(f"INSERT INTO {G} VALUES(1,1,?)",(group,))
            source.execute("UPDATE ci_owner_probe SET observation=2")
            check("normal",1,(-1,0)); check("normal",2,(-1,0))
            target.execute("UPDATE ci_owner_probe SET observation=2")
            target.execute(f"INSERT INTO {RECEIPT} VALUES(1,1,?,?)",(base,group))
            target.execute(f"UPDATE {CURSORS[1]} SET after_id=1,digest=?",(group,))
            check("normal",1,(-1,0)); check("normal",2,(-1,0))
            source.execute(f"UPDATE {CURSORS[0]} SET after_id=1,digest=?",(group,))
            check("normal",1,(1,1)); check("normal",2,(1,1))
            for db in dbs:
                db.close()
    print(f"prepared reasoning ACK ownership: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
