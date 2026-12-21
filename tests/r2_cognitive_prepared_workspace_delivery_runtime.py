"""Bounded authoritative delivery and independent workspace cursor ACK."""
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
        with tempfile.TemporaryDirectory(prefix="r2-prepared-work-delivery-") as tmp:
            dirs, paths, dbs, manifest, marker, base, _ = prepare_aux(aux, formation, Path(tmp), journal)
            work, queue, source, target = dbs
            def thread(id, state=3, native=3, seal=b"x"*32, owner=2):
                if id != 1:
                    work.execute("INSERT INTO ci_thread VALUES(?,1,?,7,?,'retained note')", (id, TOKENS[2], state))
                work.execute("INSERT INTO ci_thread_dep VALUES(?,0,?,?,?,1,1,?)", (id,TOKENS[0],owner,native,seal))
            thread(1)
            thread(2, seal=b"d"*32)  # resolved
            thread(3, state=1)
            thread(4, state=4)
            thread(5, native=9)
            thread(6, owner=1)
            def cursor():
                return work.execute("SELECT done,active,through_id,after_id FROM ci_delivery").fetchone()
            def state(id):
                return work.execute("SELECT version,state FROM ci_thread WHERE id=?", (id,)).fetchone()
            def check(expect, cut, denial=0, changed=()):
                nonlocal checks
                for db in dbs:
                    db.commit()
                before = [list(db.iterdump()) for db in dbs]
                threads = work.execute("SELECT id,version,target,stage,state,note FROM ci_thread ORDER BY id").fetchall()
                deps = work.execute("SELECT * FROM ci_thread_dep ORDER BY thread,ordinal").fetchall()
                original = marker.read_bytes(), manifest.read_bytes()
                p = subprocess.run([binary, str(manifest), str(dirs[0]), *map(str, paths), str(denial)], capture_output=True, text=True, timeout=15)
                assert p.returncode == 0 and tuple(map(int, p.stdout.strip().split(":"))) == expect, (journal, p.returncode, p.stdout, p.stderr, expect)
                assert cursor() == cut
                after = [list(db.iterdump()) for db in dbs]
                assert before[1:] == after[1:]
                assert deps == work.execute("SELECT * FROM ci_thread_dep ORDER BY thread,ordinal").fetchall()
                new = work.execute("SELECT id,version,target,stage,state,note FROM ci_thread ORDER BY id").fetchall()
                expected = [(id,ver+int(id in changed),target,stage,2 if id in changed else state,note) for id,ver,target,stage,state,note in threads]
                assert new == expected, (journal,new,expected)
                assert original == (marker.read_bytes(), manifest.read_bytes())
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                checks += 1
            def expect(rc,event=0,thread=0,tc=0,ack=0,fault=0,failed=0):
                return rc,event,thread,tc,ack,fault,failed
            check(expect(-1,1,fault=6), (0,0,0,0), 1)
            check(expect(1,1,ack=1), (0,1,6,0))
            # New dependent beyond frozen high-water is excluded.
            thread(7)
            check(expect(-1,1,1,fault=5,failed=1), (0,1,6,0), 1)
            assert state(1)==(1,3)
            check(expect(2,1,1,1,0,6,1), (0,1,6,0), 2, (1,))
            assert state(1)==(2,2)
            check(expect(1,1,1,0,1), (0,1,6,1))
            assert state(1)==(2,2)
            check(expect(1,1,2,0,1), (0,1,6,2))
            check(expect(1,1,3,0,1), (0,1,6,3))
            check(expect(1,1,5,1,1), (1,0,0,0), changed=(5,))
            assert state(4)==(1,4) and state(7)==(1,3)
            # Next actual event is 4, not 2. Exact-key delivery excludes unrelated native ID.
            source.execute("UPDATE ci_change SET generation=?,native_id=3 WHERE id=4", (TOKENS[0],))
            check(expect(1,4,ack=1), (1,4,7,0))
            check(expect(1,4,1,0,1), (1,4,7,1))
            check(expect(1,4,2,0,1), (1,4,7,2))
            check(expect(1,4,3,0,1), (1,4,7,3))
            # Deny unrelated trigger side effects in the thread checkpoint.
            work.execute("CREATE TABLE sideeffect(value INTEGER)")
            work.execute("CREATE TRIGGER extra_thread AFTER UPDATE ON ci_thread BEGIN INSERT INTO sideeffect VALUES(1); END")
            check(expect(-1,4,7,fault=5,failed=7), (1,4,7,3))
            work.execute("DROP TRIGGER extra_thread")
            assert work.execute("SELECT count(*) FROM sideeffect").fetchone()==(0,)
            # Deny cursor update independently even though thread update succeeds.
            work.execute("CREATE TRIGGER block_cursor BEFORE UPDATE ON ci_delivery BEGIN SELECT RAISE(ABORT,'ACK denied'); END")
            check(expect(2,4,7,1,0,6,7), (1,4,7,3), changed=(7,))
            work.execute("DROP TRIGGER block_cursor")
            check(expect(1,4,7,0,1), (4,0,0,0))
            assert state(7)==(2,2)
            # Delivery may use authoritative source before mirror catch-up.
            token = ("blob", TOKENS[0].hex().upper())
            owner = lambda n: image(("integer",2),("integer",n),("integer",1),token)
            event = (1,"ci_owner_probe","update",owner(1),owner(2))
            seal = digest([event],())
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)",event)
            source.execute(f"INSERT INTO {G} VALUES(1,1,?)",(seal,))
            source.execute("UPDATE ci_owner_probe SET observation=2")
            check(expect(1,9,ack=1), (4,9,7,0))
            check(expect(1,9,6,1,1), (9,0,0,0), changed=(6,))
            assert source.execute(f"SELECT after_id FROM {CURSORS[0]}").fetchone()==(0,)
            assert target.execute(f"SELECT after_id FROM {CURSORS[1]}").fetchone()==(0,)
            check(expect(0), (9,0,0,0))
            # Restore missing boundary refused, including during projection backlog.
            source.execute("DELETE FROM ci_change WHERE id=9")
            check(expect(-2), (9,0,0,0))
            source.execute("INSERT INTO ci_change(id,owner) VALUES(9,1)")
            check(expect(0), (9,0,0,0))
            for db in dbs:
                db.close()
        for exact in (False, True):
            with tempfile.TemporaryDirectory(prefix="r2-prepared-terminal-prefix-") as tmp:
                dirs, paths, dbs, manifest, _, _, _ = prepare_aux(aux, formation, Path(tmp), journal)
                work, queue, source, target = dbs
                work.execute("CREATE INDEX ci_thread_dep_owner ON ci_thread_dep(owner,thread,generation,native_id)")
                work.execute("CREATE INDEX ci_thread_dep_source ON ci_thread_dep(generation,owner,native_id,thread)")
                if exact:
                    source.execute("UPDATE ci_change SET generation=?,native_id=3 WHERE id=1", (TOKENS[0],))
                source.execute("DELETE FROM ci_change WHERE id<>1")
                work.execute("UPDATE ci_thread SET state=4 WHERE id=1")
                for thread_id in range(2, 22):
                    work.execute("INSERT INTO ci_thread VALUES(?,1,?,0,?,'prefix')",
                                 (thread_id,TOKENS[2],4 if thread_id < 21 else 3))
                work.executemany("INSERT INTO ci_thread_dep VALUES(?,0,?,2,3,1,1,?)",
                                 [(thread_id,TOKENS[0],b"x"*32) for thread_id in range(1,22)])
                for db in dbs:
                    db.commit()
                before = [list(db.iterdump()) for db in (queue, source, target)]
                for expected, cut in (
                    ((1,1,0,0,1,0,0), (0,1,21,0)),
                    ((1,1,0,0,1,0,0), (0,1,21,8)),
                    ((1,1,0,0,1,0,0), (0,1,21,16)),
                    ((1,1,21,1,1,0,0), (1,0,0,0)),
                ):
                    result = subprocess.run([binary, str(manifest), str(dirs[0]), *map(str, paths), "0"],
                                            capture_output=True, text=True, timeout=15)
                    assert result.returncode == 0 and tuple(map(int, result.stdout.strip().split(":"))) == expected, (
                        journal, exact, result.returncode, result.stdout, result.stderr, expected
                    )
                    assert work.execute("SELECT done,active,through_id,after_id FROM ci_delivery").fetchone() == cut
                    checks += 1
                assert work.execute("SELECT version,state FROM ci_thread WHERE id=21").fetchone() == (2,2)
                assert work.execute("SELECT count(*) FROM ci_thread WHERE id<21 AND version=1 AND state=4").fetchone() == (20,)
                assert before == [list(db.iterdump()) for db in (queue, source, target)]
                for db in dbs:
                    db.close()
        for mode in ("proof", "compete", "target-drift", "blocked-reopen"):
            with tempfile.TemporaryDirectory(prefix="r2-prepared-work-proof-") as tmp:
                dirs, paths, dbs, manifest, _, _, _ = prepare_aux(aux, formation, Path(tmp), journal)
                work, queue, source, target = dbs
                work.execute("INSERT INTO ci_thread_dep VALUES(1,0,?,2,3,1,1,?)",
                             (TOKENS[0], b"x"*32))
                work.execute("INSERT INTO ci_thread VALUES(2,1,?,0,3,'unrelated')", (TOKENS[2],))
                source.execute("DELETE FROM ci_change WHERE id<>1")
                for db in dbs:
                    db.commit()
                before = [list(db.iterdump()) for db in (queue, source, target)]
                result = subprocess.run([binary, str(manifest), str(dirs[0]), *map(str, paths), mode],
                                        capture_output=True, text=True, timeout=15)
                assert result.returncode == 0 and result.stdout.strip() == "workspace proof checked", (
                    journal, mode, result.returncode, result.stdout, result.stderr
                )
                assert work.execute("SELECT done,active,through_id,after_id FROM ci_delivery").fetchone() == (1,0,0,0)
                note = "competing checkpoint" if mode == "compete" else "fixture"
                assert work.execute("SELECT version,target,state,note FROM ci_thread ORDER BY id").fetchall() == [
                    (2, TOKENS[2], 2, note), (1, TOKENS[2], 3, "unrelated")
                ]
                assert before == [list(db.iterdump()) for db in (queue, source, target)]
                for db in dbs:
                    db.close()
                checks += 1
    print(f"prepared workspace delivery: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
