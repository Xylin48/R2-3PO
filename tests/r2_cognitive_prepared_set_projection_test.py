"""Checkpoint real grouped projection and placement logic on small fixtures.

No mocked projection/cut/manifest predicates. The existing canonical
reference fixture supplies the source tables; workspace, queue and five
native tables are explicit synthetic payloads, not production R2 schemas.
No C-generated state, full role assembly, runtime or deployment claim.
"""
from contextlib import ExitStack, closing
from pathlib import Path
import shutil
import sqlite3
import tempfile

import r2_cognitive_prepared_set_checkpoint as prepared
import r2_cognitive_split_restore_experiment as paired
from r2_cognitive_projection_experiment import TABLES, transaction
from r2_cognitive_projection_experiment_test import DIGEST, GEN, fixture
from r2_cognitive_projection_delivery_experiment import KNOWLEDGE_APPLICATION_ID
from r2_cognitive_projection_group_delivery_experiment import (
    RECEIPT, acknowledge_next, deliver_one, project_next, require_current_source,
    require_current_target, source_cursor, target_cursor, write_reference_group,
)
from r2_cognitive_split_index_experiment import enroll_index, load_manifest, open_role
from r2_cognitive_split_role_experiment import projection_mutation, split_catalog_digest

NATIVE = ("r2_memory.db", "r2_reality.db", "r2_fridge.db", "r2_rewards.db", "r2_addictions.db")


def refuse(operation, reason, parent, output):
    try:
        operation()
    except ValueError as error:
        assert reason in str(error), str(error)
    else:
        raise AssertionError("expected semantic refusal")
    assert not output.exists() and not list(parent.glob(".r2-split-*"))


def seed(root):
    (root / "native").mkdir(parents=True)
    paths = {role: root / f"{role}.db" for role in ("episodic", "knowledge")}
    with closing(fixture()) as original:
        # Equal numeric IDs across owners remain distinct canonical keys.
        original.execute("INSERT INTO ci_ref VALUES(1,?,2,7),(2,?,1,7)", (GEN, GEN))
        original.execute("INSERT INTO ci_owner_probe VALUES(2,1,1,?)", (GEN,))
        original.execute("INSERT INTO ci_source_revision VALUES(?,2,7,2,1,1,1,1,?)", (GEN, DIGEST))
        with closing(sqlite3.connect(paths["episodic"])) as db:
            original.backup(db)
        with closing(sqlite3.connect(paths["knowledge"], isolation_level=None)) as target:
            target.execute(f"PRAGMA application_id={KNOWLEDGE_APPLICATION_ID}")
            target.execute("PRAGMA user_version=1")
            for table, columns in TABLES.items():
                sql, = original.execute("SELECT sql FROM sqlite_schema WHERE name=?", (table,)).fetchone()
                target.execute(sql)
                target.executemany(f'INSERT INTO {table} VALUES({",".join("?" for _ in columns)})',
                                   original.execute(f"SELECT * FROM {table}"))
            target.executescript("""
                CREATE TABLE fixture_dependency(ref INTEGER PRIMARY KEY REFERENCES ci_ref(id));
                INSERT INTO fixture_dependency VALUES(1);
                CREATE TABLE fixture_invalidation(serial INTEGER NOT NULL);
                INSERT INTO fixture_invalidation VALUES(0);
                CREATE TRIGGER fixture_revision_changed AFTER UPDATE ON ci_source_revision
                    BEGIN UPDATE fixture_invalidation SET serial=serial+1; END;
            """)
    roles = {}
    for role, path in paths.items():
        with closing(open_role(root, role)) as db:
            roles[role] = path, split_catalog_digest(db)
    delivery = enroll_index(root, roles)
    payload_names = ["workspace.db", "queue.db", *(f"native/{name}" for name in NATIVE)]
    for name in payload_names:
        with closing(sqlite3.connect(root / name)) as db, db:
            db.execute("CREATE TABLE fixture_payload(id INTEGER PRIMARY KEY,payload TEXT)")
            db.execute("INSERT INTO fixture_payload VALUES(7,?),(8,?)", (name, name))
    (root / "native" / prepared.WITNESS).write_bytes(b"R2CISET1" + b"".join(delivery.identity()[:4]))
    (root / "native" / prepared.INITIALIZED).write_bytes(b"synthetic initialized marker\n")
    return delivery, payload_names


def dumps(root, names):
    result = {}
    for name in names:
        with closing(sqlite3.connect((root / name).absolute().as_uri() + "?mode=ro", uri=True)) as db:
            result[name] = list(db.iterdump())
    return result


def current(source, target, delivery):
    with transaction(source), transaction(target):
        cut = require_current_source(source, delivery)
        require_current_target(source, target, delivery, cut)
        return cut


def advance_revision(db):
    db.execute("UPDATE ci_owner_probe SET observation=observation+1")
    db.execute("UPDATE ci_source_revision SET observation=observation+1,revision=revision+1")


def run_journal(journal):
    checks = 0
    with tempfile.TemporaryDirectory(prefix="r2-actual-projection-checkpoint-") as directory, ExitStack() as stack:
        base = Path(directory)
        live, snapshot, restored = (base / name for name in ("live", "snapshot", "restored"))
        delivery, payload_names = seed(live)
        source, target = (stack.enter_context(closing(open_role(live, role)))
                          for role in ("episodic", "knowledge"))
        dbs = [source, target, *(stack.enter_context(closing(sqlite3.connect(live / name)))
                                  for name in payload_names)]
        for db in dbs:
            assert db.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
        names = ["episodic.db", "knowledge.db", *payload_names]
        initial = dumps(live, payload_names)
        calls = []

        def verifier(root, cut):
            assert load_manifest(root) == delivery and dumps(root, payload_names) == initial
            calls.append(cut)
            return True

        def capture(output):
            return prepared.checkpoint_set(live, output, NATIVE, initialized=True, verifier=verifier)

        # The source opener obeys the original semantic connection
        # contract, but the actual SQLite connection still refuses writes.
        with (closing(prepared.readonly_projection(live / "episodic.db")) as src,
              closing(prepared.readonly_projection(live / "knowledge.db")) as dst):
            assert current(src, dst, delivery) == (0, delivery.base)
            for db in (src, dst):
                try:
                    db.execute("CREATE TABLE forbidden_write(x)")
                except sqlite3.OperationalError as error:
                    assert "readonly" in str(error).lower(), str(error)
                else:
                    raise AssertionError("projection read connection accepted a write")
        checks += 1

        zero = capture(base / "zero")
        assert prepared.checked_record(base / "zero", zero)[0] == (0, delivery.base)
        checks += 1

        group = write_reference_group(source, target, delivery, advance_revision)
        assert (group.first, group.last) == (1, 2)
        assert target.execute("SELECT serial FROM fixture_invalidation").fetchone() == (0,)
        output = base / "unpublished"
        refuse(lambda: capture(output), "unacknowledged", base, output)
        checks += 1

        assert project_next(source, target, delivery) == group
        assert target.execute("SELECT serial FROM fixture_invalidation").fetchone() == (1,)
        output = base / "unacknowledged"
        refuse(lambda: capture(output), "unacknowledged", base, output)
        checks += 1

        # A destination commit can be replayed exactly once, with no
        # second invalidation. Capture is permitted only after source ACK.
        assert project_next(source, target, delivery) == group
        assert target.execute("SELECT serial FROM fixture_invalidation").fetchone() == (1,)
        assert acknowledge_next(source, target, delivery)
        cut = group.last, group.digest
        assert current(source, target, delivery) == cut
        assert target.execute(f"SELECT count(*) FROM {RECEIPT}").fetchone() == (1,)
        checks += 1

        before = dumps(live, names)
        expected = capture(snapshot)
        assert prepared.checked_record(snapshot, expected)[0] == cut
        assert dumps(live, names) == before
        assert prepared.restore_set(snapshot, restored, expected, verifier=verifier) == delivery
        assert prepared.record(restored, cut, NATIVE, True) == expected
        assert dumps(restored, names) == before
        assert calls == [(0, delivery.base), cut, cut]
        checks += 1

        # The same actual role validators also protect the paired-index
        # checkpoint API, including nonzero group tails.
        pair_snapshot, pair_restored = base / "pair-snapshot", base / "pair-restored"
        assert paired.checkpoint_split(live, pair_snapshot) == cut
        assert paired.restore_split(pair_snapshot, pair_restored, cut) == delivery
        assert dumps(pair_restored, names[:2]) == {name: before[name] for name in names[:2]}
        checks += 1

        later = write_reference_group(source, target, delivery, advance_revision)
        assert deliver_one(source, target, delivery)
        assert current(source, target, delivery) == (later.last, later.digest)
        assert target.execute("SELECT serial FROM fixture_invalidation").fetchone() == (2,)
        earlier = base / "earlier"
        assert prepared.restore_set(snapshot, earlier, expected, verifier=verifier) == delivery
        assert dumps(earlier, names) == before
        assert prepared.checked_record(snapshot, expected)[0] == cut
        checks += 1

        # Even a new byte-consistent receipt cannot make unequal canonical
        # rows into a valid acknowledged projection. Alter only a clone.
        wrong = base / "wrong-seal"
        shutil.copytree(snapshot, wrong)
        with closing(open_role(wrong, "knowledge")) as db, transaction(db, True), projection_mutation(db, delivery.pair):
            db.execute("UPDATE ci_owner_probe SET observation=observation+1")
        forged = prepared.record(wrong, cut, NATIVE, True, receipt=True)
        (wrong / prepared.RECEIPT).write_bytes(prepared.encoded(forged))
        output = base / "mismatched-rows"
        refuse(lambda: prepared.restore_set(wrong, output, forged, verifier=verifier),
               "target projection is not current", base, output)
        checks += 1

        wrong = base / "wrong-catalog"
        shutil.copytree(snapshot, wrong)
        with closing(open_role(wrong, "knowledge")) as db:
            db.execute("CREATE TABLE extra_table(x)")
        forged = prepared.record(wrong, cut, NATIVE, True, receipt=True)
        (wrong / prepared.RECEIPT).write_bytes(prepared.encoded(forged))
        output = base / "mismatched-catalog"
        refuse(lambda: prepared.restore_set(wrong, output, forged, verifier=verifier),
               "catalog differs", base, output)
        checks += 1

        assert prepared.checked_record(snapshot, expected)[0] == cut
        assert load_manifest(live) == delivery
    return checks


if __name__ == "__main__":
    total = sum(run_journal(journal) for journal in ("DELETE", "WAL"))
    print(f"actual projection checkpoint: {total}/{total} scoped cases passed")
