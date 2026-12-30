import json
from pathlib import Path
import statistics
import subprocess
import sys

root = Path(__file__).resolve().parent
sys.path.insert(0, str(root / "control" / "tests"))
from r2_cognitive_prepared_evidence_runtime import prepare_roles
from r2_cognitive_prepared_cut_runtime import CURSORS, E, G, O, R, RECEIPT, digest, rows_hash

units = 240
trials = []
for journal in ("WAL", "DELETE"):
    reference = None
    for profiled in (False, True):
        for index, arm in enumerate(("control", "preview", "preview", "control")):
            work = root / "profile-runs" / journal / f"{int(profiled)}-{index}-{arm}"
            work.mkdir(parents=True)
            binary = root / f"profile-{arm}"
            paths, dbs, manifest, schema, base = prepare_roles(binary, work, journal)
            for db in dbs:
                db.close()
            command = [binary, manifest, *paths, str(units), str(int(profiled))]
            result = subprocess.run(command, capture_output=True, check=True, text=True)
            record = json.loads(result.stdout)
            assert record["reads"] == units * 2
            paths, dbs = list(paths), []
            import sqlite3
            try:
                dbs = [sqlite3.connect(path) for path in paths]
                source, target = dbs
                seals = source.execute(f"SELECT * FROM {G} ORDER BY first").fetchall()
                receipts = target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first").fetchall()
                spans = source.execute(f"SELECT * FROM {R}").fetchall()
                assert not spans and len(seals) == len(receipts) == units
                previous = base
                for index, ((first, last, seal), receipt) in enumerate(zip(seals, receipts), 1):
                    assert (first, last) == (2 * index - 1, 2 * index)
                    events = source.execute(f"SELECT * FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence",
                                            (first, last)).fetchall()
                    assert digest(events, ()) == seal
                    assert receipt == (first, last, previous, seal)
                    previous = seal
                hashes = []
                for db, cursor in zip(dbs, CURSORS):
                    assert db.execute(f"SELECT after_id,digest FROM {cursor}").fetchone() == (units * 2, previous)
                    assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
                    assert db.execute("PRAGMA foreign_key_check").fetchall() == []
                    hashes.append(rows_hash(db, schema))
                assert hashes[0] == hashes[1]
                assert source.execute(f"SELECT count(*) FROM {O}").fetchone() == (0,)
                equivalent = (previous, hashes[0], seals, receipts)
                if reference is None:
                    reference = equivalent
                assert reference == equivalent
            finally:
                for db in dbs:
                    db.close()
            record.update(journal=journal, profiled=profiled, arm=arm,
                          terminal_cut=units * 2, terminal_digest=previous.hex(), canonical_digest=hashes[0].hex())
            (work / "profile.json").write_text(json.dumps(record, indent=2) + "\n")
            trials.append(record)
            print(json.dumps(record), flush=True)
summary = {}
for journal in ("WAL", "DELETE"):
    summary[journal] = {}
    for arm in ("control", "preview"):
        same = [r for r in trials if r["journal"] == journal and r["arm"] == arm]
        uninstrumented = [r for r in same if not r["profiled"]]
        profile = [r for r in same if r["profiled"]]
        summary[journal][arm] = dict(
            wall_ns=statistics.mean(r["wall_ns"] for r in uninstrumented),
            cpu_ns=statistics.mean(r["cpu_ns"] for r in uninstrumented),
            **{key: [r[key] for r in profile] for key in
               ("source_statements", "target_statements", "source_steps", "target_steps", "source_seal_reads")})
(root / "profile-summary.json").write_text(json.dumps(summary, indent=2) + "\n")
