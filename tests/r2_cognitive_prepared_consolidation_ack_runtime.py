"""Independent authoritative episode receipt ACK, including restart and refusal."""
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
        with tempfile.TemporaryDirectory(prefix="r2-prepared-consolidation-ack-") as tmp:
            dirs, paths, dbs, manifest, marker, base, _ = prepare_aux(aux, formation, Path(tmp), journal)
            work, queue, source, target = dbs
            queue.execute("INSERT INTO ci_job_claim_owner VALUES(1,1,?)", (b"k"*16,))
            queue.execute("UPDATE ci_job SET state=2,attempt=1 WHERE id=2")
            def check(mode="normal", id=1, expected=(-1, 0), changed=False):
                nonlocal checks
                for db in dbs:
                    db.commit()
                before = [list(db.iterdump()) for db in dbs]
                original = marker.read_bytes(), manifest.read_bytes()
                p = subprocess.run([binary, str(manifest), str(dirs[0]), *map(str, paths), mode, str(id)], capture_output=True, text=True, timeout=15)
                assert p.returncode == 0 and tuple(map(int, p.stdout.strip().split(":"))) == expected, (journal, mode, id, p.returncode, p.stdout, p.stderr, expected)
                after = [list(db.iterdump()) for db in dbs]
                assert before[0] == after[0] and before[2:] == after[2:]
                if changed:
                    assert before[1] != after[1]
                    assert queue.execute("SELECT state,attempt,episode FROM ci_job WHERE id=?", (id,)).fetchone() == (5, 1, 5)
                else:
                    assert before[1] == after[1]
                assert queue.execute("SELECT job,attempt,owner FROM ci_job_claim_owner").fetchall() == [(1, 1, b"k"*16)]
                assert original == (marker.read_bytes(), manifest.read_bytes())
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                checks += 1
            check(id=2, expected=(0, 0))
            check("proof-no-receipt", id=2, expected=(0, 0))
            check(id=999)
            for mode in ("wrong-attempt", "wrong-observation", "wrong-digest", "wrong-queue", "wrong-target", "busy-source", "busy-queue", "deny"):
                check(mode)
            queue.execute("CREATE TRIGGER block_ack BEFORE UPDATE ON ci_job BEGIN SELECT RAISE(ABORT,'test ACK failure'); END")
            check()
            queue.execute("DROP TRIGGER block_ack")
            queue.execute("CREATE TABLE sideeffect(value INTEGER)")
            queue.execute("CREATE TRIGGER extra_ack AFTER UPDATE ON ci_job BEGIN INSERT INTO sideeffect VALUES(1); END")
            check()
            assert queue.execute("SELECT count(*) FROM sideeffect").fetchone() == (0,)
            queue.execute("DROP TRIGGER extra_ack")
            queue.execute("UPDATE ci_job SET attempt=2 WHERE id=1")
            check()
            queue.execute("UPDATE ci_job SET attempt=1,state=3 WHERE id=1")
            check()
            queue.execute("UPDATE ci_job SET state=2 WHERE id=1")
            source.execute("DELETE FROM ci_member")
            check()
            source.execute("INSERT INTO ci_member VALUES(5,1,1)")
            check("proof", expected=(1, 5), changed=True)
            check(expected=(1, 5))
            check("wrong-attempt")
            queue.execute("UPDATE ci_job SET episode=6 WHERE id=1")
            check()
            queue.execute("UPDATE ci_job SET episode=5 WHERE id=1")
            source.execute("DELETE FROM ci_turn_receipt")
            check()
            source.execute("INSERT INTO ci_turn_receipt VALUES(?,2,3,1,?,1,5)", (TOKENS[0], b"d"*32))
            check(expected=(1, 5))
            # An authoritative episode receipt is independent of mirror ACK.
            token = ("blob", TOKENS[0].hex().upper())
            owner = lambda n: image(("integer", 2), ("integer", n), ("integer", 1), token)
            event = (1, "ci_owner_probe", "update", owner(1), owner(2))
            group = digest([event], ())
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", event)
            source.execute(f"INSERT INTO {G} VALUES(1,1,?)", (group,))
            source.execute("UPDATE ci_owner_probe SET observation=2")
            queue.execute("UPDATE ci_job SET state=2,episode=NULL WHERE id=1")
            check("deny")
            check("proof", expected=(1, 5), changed=True)
            assert source.execute(f"SELECT after_id FROM {CURSORS[0]}").fetchone() == (0,)
            assert target.execute(f"SELECT after_id FROM {CURSORS[1]}").fetchone() == (0,)
            target.execute("UPDATE ci_owner_probe SET observation=2")
            target.execute(f"INSERT INTO {RECEIPT} VALUES(1,1,?,?)", (base, group))
            target.execute(f"UPDATE {CURSORS[1]} SET after_id=1,digest=?", (group,))
            check(expected=(1, 5))
            assert source.execute(f"SELECT after_id FROM {CURSORS[0]}").fetchone() == (0,)
            source.execute(f"UPDATE {CURSORS[0]} SET after_id=1,digest=?", (group,))
            check(expected=(1, 5))
            for db in dbs:
                db.close()
    print(f"prepared consolidation ACK: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
