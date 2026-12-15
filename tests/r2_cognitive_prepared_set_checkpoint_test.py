"""Real coordinated file capture with an explicit toy semantic fixture.

The actual SQLite backup, flock, receipt, copy and publication functions
are exercised. The fixture substitutes the placement/cut predicates and
uses small native tables; it does not establish production R2 semantics.
"""
from contextlib import ExitStack, closing
from dataclasses import dataclass
from pathlib import Path
import sqlite3
import tempfile
from unittest.mock import patch

import r2_cognitive_prepared_set_checkpoint as prepared
import r2_cognitive_split_restore_experiment as split
from r2_cognitive_split_restore_publication_test import CUT, TOKEN, fail, no_stage, source_cut, target_cut

NATIVE = ("r2_memory.db", "r2_reality.db", "r2_fridge.db", "r2_rewards.db", "r2_addictions.db")
TOKENS = tuple(bytes([i]) * 16 for i in range(1, 5))


@dataclass(frozen=True)
class FixtureDelivery:
    def identity(self):
        return TOKENS


DELIVERY = FixtureDelivery()


def binding(root):
    if prepared.audit._read_snapshot_manifest(root / prepared.MANIFEST)[0] != TOKEN:
        raise ValueError("fixture placement differs")
    return DELIVERY


def require_source(db, delivery):
    assert delivery == DELIVERY
    return source_cut(db, TOKEN)


def require_target(source, target, delivery, cut):
    assert delivery == DELIVERY
    target_cut(source, target, TOKEN, cut)


def read_payload(path):
    with closing(prepared.audit._readonly_connection(path)) as db:
        db.row_factory = None
        return db.execute("SELECT id,payload FROM fixture_payload ORDER BY id").fetchall()


def run_journal(journal):
    count = 0
    with tempfile.TemporaryDirectory(prefix="r2-prepared-set-") as directory, ExitStack() as stack:
        base = Path(directory)
        live, snapshot, restored = (base / name for name in ("live", "snapshot", "restored"))
        (live / "native").mkdir(parents=True)
        names = [*(f"{role}.db" for role in prepared.ROLES), *(f"native/{name}" for name in NATIVE)]
        originals = {}
        for i, name in enumerate(names):
            db = stack.enter_context(closing(sqlite3.connect(live / name)))
            assert db.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
            db.execute("CREATE TABLE fixture_payload(id INTEGER PRIMARY KEY,payload TEXT)")
            db.execute("INSERT INTO fixture_payload VALUES(?,?)", (i + 1, name + ":pending retained"))
            if name in ("episodic.db", "knowledge.db"):
                db.execute("CREATE TABLE fixture_cut(n INTEGER,digest BLOB,binding BLOB,ack INTEGER)")
                db.execute("INSERT INTO fixture_cut VALUES(?,?,?,?)", (*CUT, TOKEN, CUT[0]))
            db.commit()
            originals[name] = db
        prepared.publish_record(live, prepared.MANIFEST, TOKEN)
        marker = live / "native" / prepared.WITNESS
        witness = b"R2CISET1" + b"".join(TOKENS)
        marker.write_bytes(witness)
        initialized = live / "native" / prepared.INITIALIZED
        initialized.write_bytes(b"fixture initialized marker\n")
        expected_rows = {name: db.execute("SELECT * FROM fixture_payload").fetchall()
                         for name, db in originals.items()}
        for module in (prepared, split):
            stack.enter_context(patch.multiple(module, load_manifest=binding,
                                               require_current_source=require_source,
                                               require_current_target=require_target))
        # The explicit toy schema does not contain a retained event stream.
        # Real enrolled projection history is tested without this substitute.
        stack.enter_context(patch.object(split, "verify_history_cut",
            lambda source, target, delivery: require_target(source, target, delivery, require_source(source, delivery))))

        def verify(root, cut):
            assert cut == CUT and binding(root) == DELIVERY
            assert {name: read_payload(root / name) for name in names} == expected_rows
            # The captured set's locks are independent of the original.
            with prepared.audit._exclusive_native_directory(root / "native") as fd:
                dbs, _ = prepared.paths(root, NATIVE, True)
                with prepared.audit._exclusive_snapshot_directories(fd, root / "native", dbs) as validate:
                    validate()
            return True

        def capture(output, verifier=verify):
            return prepared.checkpoint_set(live, output, NATIVE, initialized=True, verifier=verifier)

        def restore(output, expected, verifier=verify):
            return prepared.restore_set(snapshot, output, expected, verifier=verifier)

        source_files = [live / name for name in names]
        source_files += [Path(str(path) + "-wal") for path in source_files if Path(str(path) + "-wal").exists()]
        before = {path: prepared.audit._snapshot_digest(path) for path in source_files}
        expected = capture(snapshot)
        assert len(expected["files"]) == len(names) + 3
        assert prepared.checked_record(snapshot, expected) == (CUT, tuple(sorted(NATIVE)), True)
        assert restore(restored, expected) == DELIVERY
        assert prepared.record(restored, CUT, NATIVE, True) == expected
        assert not (restored / prepared.RECEIPT).exists()
        assert {path: prepared.audit._snapshot_digest(path) for path in source_files} == before
        count += 1

        output = base / "native-locked"
        with prepared.audit._exclusive_native_directory(live / "native"):
            fail(lambda: capture(output), OSError, "in use")
        no_stage(base, output)
        count += 1

        output = base / "derived-locked"
        with prepared.audit._exclusive_native_directory(live):
            fail(lambda: capture(output), OSError, "in use")
        no_stage(base, output)
        count += 1

        output = base / "pending-cut"
        source = originals["episodic.db"]
        source.execute("UPDATE fixture_cut SET ack=6")
        source.commit()
        try:
            fail(lambda: capture(output), ValueError, "unacknowledged")
        finally:
            source.execute("UPDATE fixture_cut SET ack=7")
            source.commit()
        no_stage(base, output)
        count += 1

        output = base / "witness-mismatch"
        marker.write_bytes(b"R2CISET1" + b"z" * 64)
        try:
            fail(lambda: capture(output), ValueError, "native witness differs")
        finally:
            marker.write_bytes(witness)
        no_stage(base, output)
        count += 1

        output = base / "undeclared-native"
        extra = live / "native" / "undeclared.db"
        extra.write_bytes(b"unexpected")
        try:
            fail(lambda: capture(output), ValueError, "inventory differs")
        finally:
            extra.unlink()
        no_stage(base, output)
        count += 1

        output = base / "missing-initialized"
        saved_marker = initialized.read_bytes()
        initialized.unlink()
        try:
            fail(lambda: capture(output), ValueError, "inventory differs")
        finally:
            initialized.write_bytes(saved_marker)
        no_stage(base, output)
        count += 1

        output = base / "rejected-semantic"
        fail(lambda: capture(output, lambda *_: False), ValueError, "semantic verifier did not accept")
        no_stage(base, output)
        count += 1

        def changed_verifier(root, cut):
            assert verify(root, cut)
            with closing(sqlite3.connect(root / "queue.db")) as db:
                db.execute("UPDATE fixture_payload SET payload='changed by verifier'")
                db.commit()
            return True

        output = base / "mutated-checkpoint"
        fail(lambda: capture(output, changed_verifier), ValueError, "verification changed sealed images")
        no_stage(base, output)
        count += 1

        output = base / "mutated-restore"
        fail(lambda: restore(output, expected, changed_verifier), ValueError, "verification changed sealed images")
        no_stage(base, output)
        count += 1

        output = base / "wrong-selected-seal"
        wrong = {**expected, "cut": [CUT[0] - 1, CUT[1].hex()]}
        fail(lambda: restore(output, wrong), ValueError, "receipt or images differ")
        no_stage(base, output)
        count += 1

        output = base / "tampered-native"
        native_copy = snapshot / "native" / NATIVE[0]
        original_bytes = native_copy.read_bytes()
        with closing(sqlite3.connect(native_copy)) as db:
            db.execute("UPDATE fixture_payload SET payload='different native event'")
            db.commit()
        # A new self-consistent receipt is not the caller-selected seal.
        receipt_path = snapshot / prepared.RECEIPT
        original_receipt = receipt_path.read_bytes()
        receipt_path.write_bytes(prepared.encoded(prepared.record(snapshot, CUT, NATIVE, True, receipt=True)))
        try:
            fail(lambda: restore(output, expected), ValueError, "receipt or images differ")
        finally:
            native_copy.write_bytes(original_bytes)
            receipt_path.write_bytes(original_receipt)
        no_stage(base, output)
        count += 1

        output = base / "later-source"
        originals["workspace.db"].execute("UPDATE fixture_payload SET payload='later source state'")
        originals["workspace.db"].commit()
        assert restore(output, expected) == DELIVERY
        assert prepared.record(output, CUT, NATIVE, True) == expected
        assert prepared.checked_record(snapshot, expected) == (CUT, tuple(sorted(NATIVE)), True)
        count += 1
    return count


if __name__ == "__main__":
    total = sum(run_journal(journal) for journal in ("DELETE", "WAL"))
    print(f"prepared set checkpoint: {total}/{total} cases passed")
