"""Prepared open using the original native witness and external manifest."""
import fcntl
import json
from pathlib import Path
import os
import sqlite3
import stat
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, CURSORS
from r2_cognitive_prepared_cut_runtime import setup, schema_hash, rows_hash, E, G, RECEIPT, digest, image


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-native-open-") as tmp:
            root = Path(tmp)
            dirs = [root / name for name in ("native", "work", "queue", "episode", "knowledge")]
            for d in dirs:
                d.mkdir()
            paths = [d / "main.db" for d in dirs[1:]]
            work, queue, source, target = dbs = [sqlite3.connect(p) for p in paths]
            for db in dbs:
                db.execute(f"PRAGMA journal_mode={journal}")
            for db, app in ((work, 1379021655), (queue, 1379021656)):
                db.execute(f"PRAGMA application_id={app}")
                db.execute("PRAGMA user_version=1")
            work.execute("CREATE TABLE ci_workspace_meta(id INTEGER PRIMARY KEY,store BLOB,generation INTEGER,next_id INTEGER,q1 INTEGER,q2 INTEGER,q3 INTEGER,q4 INTEGER,q5 INTEGER)")
            work.execute("INSERT INTO ci_workspace_meta VALUES(1,?,0,1,2,2,2,2,2)", (TOKENS[0],))
            work.execute("CREATE TABLE ci_delivery(id INTEGER PRIMARY KEY,target BLOB,journal BLOB,done INTEGER,active INTEGER,through_id INTEGER,after_id INTEGER)")
            work.execute("INSERT INTO ci_delivery VALUES(1,?,?,0,0,0,0)", TOKENS[2:4])
            queue.execute("CREATE TABLE ci_queue_meta(id INTEGER PRIMARY KEY,token BLOB,target BLOB)")
            queue.execute("INSERT INTO ci_queue_meta VALUES(1,?,?)", TOKENS[1:3])
            for i, db in enumerate((source, target)):
                setup(db, i)
            schema, base = schema_hash(source), rows_hash(source, schema_hash(source))
            manifest = root / "split-projection.json"
            record = {"format": 3, "placement": PLACEMENT.hex(), "delivery": [v.hex() for v in (*TOKENS, schema, base)],
                      "catalogs": {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), (source, target))}}
            manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
            for i, db in enumerate((source, target)):
                db.execute(f"UPDATE {CURSORS[i]} SET schema_hash=?,base_hash=?,digest=?", (schema, base, base))
            marker = dirs[0] / ".r2-cognitive-set-v1"
            pending = dirs[0] / ".r2-cognitive-set-v1.pending"
            witness = b"R2CISET1" + b"".join(TOKENS[:4])
            def native_entries():
                out = []
                for path in sorted(dirs[0].iterdir()):
                    st = path.lstat()
                    out.append((path.name, st.st_ino, st.st_mode, st.st_nlink, st.st_size,
                                path.read_bytes() if stat.S_ISREG(st.st_mode) else None))
                return out
            def check(expected, mode="normal", actual=None, busy=None, manifest_path=None):
                nonlocal checks
                for db in dbs:
                    db.commit()
                before = [list(db.iterdump()) for db in dbs]
                marker_before = native_entries()
                config_before = manifest.read_bytes()
                if busy is not None:
                    fd = os.open(busy, os.O_RDONLY | os.O_DIRECTORY)
                    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                try:
                    p = subprocess.run([binary, str(manifest_path or manifest), str(dirs[0]), *map(str, actual or paths), mode], capture_output=True, text=True, timeout=10)
                    assert p.returncode == 0 and p.stdout.strip() == str(expected), (journal, checks, mode, p.returncode, p.stdout, p.stderr)
                finally:
                    if busy is not None:
                        os.close(fd)
                assert before == [list(db.iterdump()) for db in dbs], "opening changed logical state"
                assert marker_before == native_entries() and config_before == manifest.read_bytes()
                for d in dirs:
                    fd = os.open(d, os.O_RDONLY | os.O_DIRECTORY)
                    try:
                        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    finally:
                        os.close(fd)
                checks += 1
            check(0, "read")
            check(-1)
            pending.write_bytes(witness)
            check(2, "read")
            check(-1)
            os.link(pending, marker)
            check(3, "read")
            check(-1)
            pending.unlink()
            check(1, "read")
            check(0)
            pending.write_bytes(witness)
            check(-1, "read")
            check(-1)
            pending.unlink()
            for raw in (b"BADMAGIC" + witness[8:], witness[:-1], witness + b"x", witness[:8] + bytes(16) + witness[24:]):
                marker.write_bytes(raw)
                check(-1, "read")
                check(-1)
            marker.write_bytes(witness[:8] + b"z" * 16 + witness[24:])
            check(1, "read")
            check(-1)
            marker.write_bytes(witness)
            alias = root / "marker-alias"
            os.link(marker, alias)
            check(-1, "read")
            check(-1)
            alias.unlink()
            marker.unlink()
            alias.write_bytes(witness)
            marker.symlink_to(alias)
            check(-1, "read")
            check(-1)
            marker.unlink()
            marker.mkdir()
            check(-1)
            marker.rmdir()
            os.mkfifo(marker)
            check(-1)
            marker.unlink()
            marker.write_bytes(witness)
            check(0)
            wrong = root / "wrong-manifest"
            check(-1, manifest_path=wrong)
            wrong.symlink_to(manifest)
            check(-1, manifest_path=wrong)
            wrong.unlink()
            os.link(manifest, wrong)
            check(-1)
            check(-1, manifest_path=wrong)
            wrong.unlink()
            wrong.mkdir()
            check(-1, manifest_path=wrong)
            wrong.rmdir()
            os.mkfifo(wrong)
            check(-1, manifest_path=wrong)
            wrong.unlink()
            original = manifest.read_bytes()
            for raw in (b"", b"x" * 1025, original + b"\n", original.replace(b'"format": 3', b'"format": 2'),
                        original.replace(TOKENS[0].hex().encode(), b"aa" * 16, 1),
                        original.replace(PLACEMENT.hex().encode(), b"bb" * 16, 1)):
                wrong.write_bytes(raw)
                check(-1, manifest_path=wrong)
            wrong.unlink()
            check(-1, "quota")
            check(-1, busy=dirs[4])
            missing = dirs[4] / "missing.db"
            check(-1, actual=[*paths[:3], missing])
            assert not missing.exists()
            check(-1, actual=[*paths[:2], paths[3], paths[2]])
            check(0)
            token = ("blob", TOKENS[0].hex().upper())
            ref = lambda n: image(("integer", 1), token, ("integer", 2), ("integer", n))
            event = (1, "ci_ref", "update", ref(3), ref(4))
            seal = digest([event], ())
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", event)
            source.execute(f"INSERT INTO {G} VALUES(1,1,?)", (seal,))
            source.execute("UPDATE ci_ref SET native_id=4")
            check(1)
            target.execute("UPDATE ci_ref SET native_id=4")
            target.execute(f"INSERT INTO {RECEIPT} VALUES(1,1,?,?)", (base, seal))
            target.execute(f"UPDATE {CURSORS[1]} SET after_id=1,digest=?", (seal,))
            check(2)
            source.execute(f"UPDATE {CURSORS[0]} SET after_id=1,digest=?", (seal,))
            check(0)
            for db in dbs:
                db.close()
    print(f"prepared native witness open: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
