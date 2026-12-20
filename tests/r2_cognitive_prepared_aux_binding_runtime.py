"""Original workspace and journal/receipt readers at prepared startup."""
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, CURSORS
from r2_cognitive_prepared_cut_runtime import setup, schema_hash, rows_hash, E, G, RECEIPT, digest, image


def prepare_aux(binary, formation, root, journal):
    dirs = [root / name for name in ("native", "work", "queue", "episode", "knowledge")]
    for d in dirs:
        d.mkdir()
    paths = [d / "main.db" for d in dirs[1:]]
    template = root / "original.db"
    subprocess.run([formation, "seed", str(template)], check=True)
    subprocess.run([binary, "seed-work", str(paths[0])], check=True)
    subprocess.run([formation, "seed-queue", str(template), str(paths[1])], check=True)
    work, queue, source, target = dbs = [sqlite3.connect(p) for p in paths]
    for db in dbs:
        db.execute(f"PRAGMA journal_mode={journal}")
    work.execute("UPDATE ci_workspace_meta SET store=?,generation=1,next_id=8", (TOKENS[0],))
    work.executescript("""
        CREATE TABLE main.ci_thread(id INTEGER PRIMARY KEY AUTOINCREMENT,version INTEGER NOT NULL CHECK(version>0),target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16),stage INTEGER NOT NULL CHECK(stage>=0),state INTEGER NOT NULL CHECK(state BETWEEN 1 AND 5),note TEXT NOT NULL CHECK(length(CAST(note AS BLOB))<=1024));
        CREATE TABLE main.ci_thread_dep(thread INTEGER NOT NULL REFERENCES ci_thread(id),ordinal INTEGER NOT NULL CHECK(ordinal BETWEEN 0 AND 15),generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16),owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),native_id INTEGER NOT NULL CHECK(native_id>0),observation INTEGER NOT NULL,revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision),digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),PRIMARY KEY(thread,ordinal),UNIQUE(thread,generation,owner,native_id));
        CREATE TABLE main.ci_delivery(id INTEGER PRIMARY KEY CHECK(id=1),target BLOB NOT NULL,journal BLOB NOT NULL,done INTEGER NOT NULL,active INTEGER NOT NULL,through_id INTEGER NOT NULL,after_id INTEGER NOT NULL);
    """)
    work.execute("INSERT INTO ci_delivery VALUES(1,?,?,0,0,0,0)", TOKENS[2:4])
    work.execute("INSERT INTO ci_thread VALUES(1,1,?,0,3,'fixture')", (TOKENS[2],))
    work.execute("INSERT INTO ci_workspace_item VALUES(1,?,2,3,4,2,?,1,1)", (b"z"*16, b"d"*32))
    for i, db in enumerate((source, target)):
        setup(db, i)
    with sqlite3.connect(template) as seed:
        for name in ("ci_episode", "ci_member"):
            source.execute(seed.execute("SELECT sql FROM sqlite_schema WHERE name=?", (name,)).fetchone()[0])
    source.executescript("""
        CREATE TABLE main.ci_turn_receipt(generation BLOB NOT NULL,owner INTEGER NOT NULL CHECK(owner=2),native_id INTEGER NOT NULL CHECK(native_id>0),revision INTEGER NOT NULL CHECK(revision>0),digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),method INTEGER NOT NULL CHECK(method=1),episode INTEGER NOT NULL REFERENCES ci_episode(id),PRIMARY KEY(generation,owner,native_id,revision,digest,method));
        CREATE TABLE main.ci_change(id INTEGER PRIMARY KEY AUTOINCREMENT,owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),generation BLOB,native_id INTEGER,CHECK((generation IS NULL AND native_id IS NULL) OR (typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16) AND typeof(native_id)='integer' AND native_id>0)));
        INSERT INTO ci_change(id,owner) VALUES(1,2),(4,2),(9,1);
        INSERT INTO ci_episode(id,anchor_ref,kind) VALUES(5,1,'conversation_turn');
        INSERT INTO ci_member VALUES(5,1,1);
    """)
    source.execute("INSERT INTO ci_turn_receipt VALUES(?,2,3,1,?,1,5)", (TOKENS[0], b"d"*32))
    queue.execute("INSERT INTO ci_job(id,generation,owner,native_id,revision,digest,observation,method,state,attempt,episode) VALUES(1,?,2,3,1,?,1,1,2,1,NULL)", (TOKENS[0], b"d"*32))
    queue.execute("INSERT INTO ci_job(id,generation,owner,native_id,revision,digest,observation,method,state,attempt,episode) VALUES(2,?,2,9,1,?,1,1,1,0,NULL)", (TOKENS[0], b"e"*32))
    schema, base = schema_hash(source), rows_hash(source, schema_hash(source))
    manifest = root / "manifest.json"
    def seal_catalog():
        record = {"format": 3, "placement": PLACEMENT.hex(), "delivery": [v.hex() for v in (*TOKENS, schema, base)],
                  "catalogs": {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), (source, target))}}
        manifest.write_text(json.dumps(record, sort_keys=True)+"\n", encoding="ascii")
    seal_catalog()
    for i, db in enumerate((source, target)):
        db.execute(f"UPDATE {CURSORS[i]} SET schema_hash=?,base_hash=?,digest=?", (schema, base, base))
    marker = dirs[0] / ".r2-cognitive-set-v1"
    marker.write_bytes(b"R2CISET1" + b"".join(TOKENS[:4]))
    return dirs, paths, dbs, manifest, marker, base, seal_catalog


def run(binary, formation):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-aux-") as tmp:
            root = Path(tmp)
            dirs, paths, dbs, manifest, marker, base, seal_catalog = prepare_aux(binary, formation, root, journal)
            work, queue, source, target = dbs
            def check(expected, mode="normal", id=0):
                nonlocal checks
                for db in dbs:
                    db.commit()
                before = [list(db.iterdump()) for db in dbs]
                native = marker.read_bytes(), manifest.read_bytes()
                p = subprocess.run([binary, str(manifest), str(dirs[0]), *map(str, paths), mode, str(id)], capture_output=True, text=True, timeout=15)
                assert p.returncode == 0 and tuple(map(int, p.stdout.strip().split(":"))) == expected, (journal, mode, id, p.returncode, p.stdout, p.stderr, expected)
                assert before == [list(db.iterdump()) for db in dbs]
                assert native == (marker.read_bytes(), manifest.read_bytes())
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                checks += 1
            def want(status=0, state=0, count=1, done=0, active=0, through=0, after=0, job=0, jobstate=0, episode=0, receipt=0):
                return status, state, count, done, active, through, after, job, jobstate, episode, receipt
            failure = want(-1, -1, 0)
            check(want())  # stale generation is a valid retained activation, not fresh evidence
            check(want(), "proof")  # unchanged roles and same/other-handle invalidation
            check(want(1, job=1, jobstate=2, receipt=5), "job", 1)
            check(want(1, job=2, jobstate=1), "job", 2)
            check(want(), "job", 999)
            check(want(-1), "job", 0)
            queue.execute("UPDATE ci_job SET state=5,episode=5 WHERE id=1")
            check(want(1, job=1, jobstate=5, episode=5, receipt=5), "job", 1)
            queue.execute("UPDATE ci_job SET episode=6 WHERE id=1")
            check(want(-1), "job", 1)
            queue.execute("UPDATE ci_job SET episode=5 WHERE id=1")
            source.execute("DELETE FROM ci_member")
            check(want(-1), "job", 1)
            source.execute("INSERT INTO ci_member VALUES(5,1,1)")
            queue.execute("UPDATE ci_job SET state=5,episode=5 WHERE id=2")
            check(want(-1), "job", 2)
            queue.execute("UPDATE ci_job SET state=1,episode=NULL WHERE id=2")
            queue.execute("UPDATE ci_job SET observation=1.5 WHERE id=2")
            check(want())  # malformed payload does not pin the entire queue at startup
            check(want(-1), "job", 2)
            queue.execute("UPDATE ci_job SET observation=1 WHERE id=2")
            work.execute("UPDATE ci_workspace_item SET observation=1")
            check(failure)
            work.execute("UPDATE ci_workspace_item SET observation=4")
            work.execute("UPDATE ci_workspace_item SET state=3")
            check(failure)
            work.execute("UPDATE ci_workspace_item SET state=1")
            work.execute("UPDATE ci_workspace_meta SET next_id=1")
            check(failure)
            work.execute("UPDATE ci_workspace_meta SET next_id=8")
            work.execute("INSERT INTO ci_workspace_item SELECT 2,generation,owner,4,observation,revision,digest,priority,state FROM ci_workspace_item WHERE id=1")
            check(want(count=2))
            work.execute("INSERT INTO ci_workspace_item SELECT 3,generation,owner,5,observation,revision,digest,priority,state FROM ci_workspace_item WHERE id=1")
            check(failure)
            work.execute("DELETE FROM ci_workspace_item WHERE id>1")
            work.execute("UPDATE ci_thread SET target=?", (b"z"*16,))
            check(failure)
            work.execute("UPDATE ci_thread SET target=?", (TOKENS[2],))
            work.execute("UPDATE ci_delivery SET done=1,active=4,through_id=7,after_id=2")
            check(want(done=1, active=4, through=7, after=2))  # journal gaps are legal
            work.execute("UPDATE ci_delivery SET active=9")
            check(failure)  # skipped real event
            work.execute("UPDATE ci_delivery SET active=4,done=2")
            check(failure)  # acknowledged event absent
            work.execute("UPDATE ci_delivery SET done=1,active=4,after_id=8")
            check(failure)
            work.execute("UPDATE ci_delivery SET after_id=2")
            source.execute("DELETE FROM ci_change WHERE id=4")
            check(failure)
            source.execute("INSERT INTO ci_change(id,owner) VALUES(4,2)")
            work.execute("UPDATE ci_delivery SET active=0,through_id=0,after_id=0")
            check(want(done=1))
            work.execute("UPDATE ci_delivery SET done=9")
            check(want(done=9))
            work.execute("UPDATE ci_delivery SET done=0")
            work.execute("ALTER TABLE ci_workspace_item RENAME TO unavailable")
            check(failure)
            work.execute("ALTER TABLE unavailable RENAME TO ci_workspace_item")
            queue.execute("ALTER TABLE ci_job_claim_owner RENAME TO unavailable")
            check(failure)
            queue.execute("ALTER TABLE unavailable RENAME TO ci_job_claim_owner")
            source.execute("ALTER TABLE ci_change RENAME TO unavailable")
            seal_catalog()
            check(failure)  # a resealed catalog without required semantic shape is not ready
            source.execute("ALTER TABLE unavailable RENAME TO ci_change")
            seal_catalog()
            check(want())
            # Semantic binding remains legal during pending projection and replay.
            token = ("blob", TOKENS[0].hex().upper())
            owner = lambda n: image(("integer", 2), ("integer", n), ("integer", 1), token)
            event = (1, "ci_owner_probe", "update", owner(1), owner(2))
            group = digest([event], ())
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", event)
            source.execute(f"INSERT INTO {G} VALUES(1,1,?)", (group,))
            source.execute("UPDATE ci_owner_probe SET observation=2")
            check(want(state=1))
            check(want(1, state=1, job=1, jobstate=5, episode=5, receipt=5), "job", 1)
            target.execute("UPDATE ci_owner_probe SET observation=2")
            target.execute(f"INSERT INTO {RECEIPT} VALUES(1,1,?,?)", (base, group))
            target.execute(f"UPDATE {CURSORS[1]} SET after_id=1,digest=?", (group,))
            check(want(state=2))
            source.execute(f"UPDATE {CURSORS[0]} SET after_id=1,digest=?", (group,))
            check(want())
            for db in dbs:
                db.close()
    print(f"prepared auxiliary binding: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
