"""Cross-language source-group digest checks on disposable SQLite files."""
import hashlib
import json
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, SCHEMA, BASE, PLACEMENT, catalog, seed

E = "r2_ci_projection_event_v1"
G = "r2_ci_projection_group_v1"
O = "r2_ci_projection_open_group_v1"
R = "r2_ci_projection_ref_replace_v1"


from r2_cognitive_prepared_cut_verification import image, group_digest


def digest(rows, spans):
    return group_digest(rows, spans, TOKENS[:5])

def run(binary):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-group-") as tmp:
        root = Path(tmp)
        path = root / "source.db"
        manifest = root / "split-projection.json"
        db = sqlite3.connect(path)
        seed(db, 0)
        db.execute(f"CREATE TABLE {E}(sequence INTEGER PRIMARY KEY AUTOINCREMENT,entity TEXT,operation TEXT,before_row TEXT,after_row TEXT)")
        db.execute(f"CREATE TABLE {G}(first INTEGER PRIMARY KEY,last INTEGER UNIQUE,digest BLOB)")
        db.execute(f"CREATE TABLE {O}(id INTEGER PRIMARY KEY,first INTEGER)")
        db.execute(f"CREATE TABLE {R}(first INTEGER PRIMARY KEY,last INTEGER UNIQUE)")
        db.commit()
        record = {"format": 3, "placement": PLACEMENT.hex(), "delivery": [v.hex() for v in (*TOKENS, SCHEMA, BASE)],
                  "catalogs": {"episodic": catalog(db).hex(), "knowledge": bytes(32).hex()}}
        manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
        checks = 0

        def check(after, code=0, output="idle", mode=None):
            nonlocal checks
            db.commit()
            command = [binary, str(manifest), str(path), str(after)]
            if mode:
                command.append(mode)
            p = subprocess.run(command, capture_output=True, text=True, timeout=10)
            assert p.returncode == code, (after, p.returncode, p.stdout, p.stderr)
            if code == 0:
                assert p.stdout.strip() == output, p.stdout
            checks += 1

        def replace(rows, spans=(), seal=None):
            db.execute(f"DELETE FROM {E}")
            db.execute(f"DELETE FROM {G}")
            db.execute(f"DELETE FROM {R}")
            db.execute("DELETE FROM sqlite_sequence WHERE name=?", (E,))
            db.executemany(f"INSERT INTO {E} VALUES(?,?,?,?,?)", rows)
            db.executemany(f"INSERT INTO {R} VALUES(?,?)", spans)
            seal = digest(rows, spans) if seal is None else seal
            db.execute(f"INSERT INTO {G} VALUES(?,?,?)", (rows[0][0], rows[-1][0], seal))
            return f"{rows[0][0]}:{rows[-1][0]}:{seal.hex()}"

        check(0)
        check(1, 1)
        token = ("blob", "AB" * 16)
        ref = image(("integer", 1), token, ("integer", 2), ("integer", 3))
        new = image(("integer", 1), token, ("integer", 2), ("integer", 4))
        probe = image(("integer", 7), ("integer", 1), ("integer", 3), ("null", None))
        rev = image(token, ("integer", 7), ("integer", 1), ("integer", 5), ("integer", 5),
                    ("integer", 1), ("integer", 1), ("integer", 1), ("blob", "CD" * 32))
        rows = [(1, "ci_ref", "insert", None, ref), (2, "ci_owner_probe", "insert", None, probe),
                (3, "ci_source_revision", "insert", None, rev), (4, "ci_ref", "delete", ref, None),
                (5, "ci_ref", "insert", None, new)]
        spans = ((4, 5),)
        good = replace(rows, spans)
        check(0, output=good)
        check(5)
        check(4, 1)
        check(-1, 1)
        db.execute(f"INSERT INTO {O} VALUES(1,6)")
        check(0, 1)
        db.execute(f"DELETE FROM {O}")
        db.execute("UPDATE sqlite_sequence SET seq=6 WHERE name=?", (E,))
        check(0, 1)
        replace(rows, spans, bytes(32))
        check(0, 1)
        replace(rows, ((3, 5),))
        check(0, 1)
        replace(rows, ((0, 1),))
        check(0, 1)
        replace(rows[:1] + rows[2:], spans)
        check(0, 1)
        bad = rows.copy(); bad[0] = (1, "ci_ref", "insert", None, ref.replace("AB", "ab"))
        replace(bad, spans)
        check(0, 1)
        bad = rows.copy(); bad[1] = (2, "ci_owner_probe", "insert", None, probe.replace('["integer",3]', '["integer",1]'))
        replace(bad, spans)
        check(0, 1)
        bad = rows.copy(); bad[2] = (3, "ci_source_revision", "insert", None, rev.replace('["integer",5]', '["integer",0]', 1))
        replace(bad, spans)
        check(0, 1)
        bad = rows.copy(); bad[0] = (1, "ci_ref", "delete", None, ref)
        replace(bad, spans)
        check(0, 1)
        replace(rows, spans)
        db.execute(f"UPDATE {G} SET first=2")
        check(0, 1)
        good = replace(rows, spans)
        check(0, output=good)
        # Each earlier span ends before the last two groups. Their count
        # must not determine how much work either hot overlap query does.
        db.execute(f"DELETE FROM {E}")
        db.execute(f"DELETE FROM {G}")
        db.execute(f"DELETE FROM {R}")
        db.execute("DELETE FROM sqlite_sequence WHERE name=?", (E,))
        for seq in range(1, 513):
            original = image(("integer",seq),token,("integer",2),("integer",seq))
            event = (seq,"ci_ref","insert",None,original)
            span = (seq,seq)
            seal = digest((event,),(span,))
            db.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", event)
            db.execute(f"INSERT INTO {R} VALUES(?,?)", span)
            db.execute(f"INSERT INTO {G} VALUES(?,?,?)", (seq,seq,seal))
            if seq in (511,512):
                check_output = f"{seq}:{seq}:{seal.hex()}"
                if seq == 511:
                    prior_output = check_output
        check(511, output=check_output, mode="tail")
        check(510, output=prior_output, mode="tail")
        check(512, output="history", mode="history")
        # Use this intentionally permissive fixture schema to simulate a
        # damaged earlier span extending across the next group's boundary.
        db.execute(f"DELETE FROM {R} WHERE first=512")
        db.execute(f"UPDATE {R} SET last=512 WHERE first=1")
        check(511, 1)
        check(512, 1, mode="history")
        db.close()
        print(f"prepared group digest: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
