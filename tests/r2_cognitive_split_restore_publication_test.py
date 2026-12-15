"""Paired checkpoint publication regression with real SQLite and filesystem I/O.

This fixture substitutes only the semantic binding/cut predicates with a
small explicit schema. It exercises the actual checkpoint, backup, digest,
copy, directory publication and cleanup code, not full role equivalence.
"""
from contextlib import ExitStack, closing
from pathlib import Path
import sqlite3
import tempfile
from unittest.mock import patch

import r2_cognitive_split_restore_experiment as split

TOKEN = b"fixture-binding\n"
CUT = (7, bytes([0xa3]) * 32)


def read_binding(root):
    return split.audit._read_snapshot_manifest(root / split.MANIFEST)[0]


def write_binding(root, binding):
    split.publish_record(root, split.MANIFEST, binding)


def source_cut(db, binding):
    row = db.execute("SELECT n,digest,binding,ack FROM fixture_cut").fetchone()
    if not row or row[2] != binding or row[0] != row[3]:
        raise ValueError("fixture source has unacknowledged cut or different binding")
    return row[:2]


def target_cut(source, target, binding, cut):
    if source_cut(source, binding) != cut or source_cut(target, binding) != cut:
        raise ValueError("fixture target projection is not current")


def history_cut(source, target, binding):
    # This toy fixture has only its explicit cut predicate, not a retained
    # projection event stream. The real-history checkpoint tests run the
    # unmodified acceptance path with actual enrolled projection owners.
    target_cut(source, target, binding, source_cut(source, binding))


def fail(operation, expected, reason=None):
    try:
        operation()
    except expected as error:
        if reason is not None:
            assert reason in str(error), str(error)
    else:
        raise AssertionError("expected refusal")


def no_stage(parent, output):
    assert not output.exists() and not output.is_symlink()
    assert not list(parent.glob(".r2-split-*"))


def unchanged(snapshot, expected):
    assert split.checked_snapshot(snapshot, CUT) == expected


def run_journal(journal):
    count = 0
    with tempfile.TemporaryDirectory(prefix="r2-split-publication-") as directory, ExitStack() as stack:
        base = Path(directory)
        live, snapshot, restored = (base / name for name in ("live", "snapshot", "restored"))
        live.mkdir()
        for role in split.ROLES:
            db = stack.enter_context(closing(sqlite3.connect(live / f"{role}.db")))
            assert db.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
            db.execute("CREATE TABLE fixture_cut(n INTEGER,digest BLOB,binding BLOB,ack INTEGER)")
            db.execute("INSERT INTO fixture_cut VALUES(?,?,?,?)", (*CUT, TOKEN, CUT[0]))
            db.commit()
        # Keep original connections open, including the WAL case, while
        # the actual independent backup readers capture committed data.
        write_binding(live, TOKEN)
        stack.enter_context(patch.multiple(split, load_manifest=read_binding,
                                           publish_manifest=write_binding,
                                           require_current_source=source_cut,
                                           require_current_target=target_cut,
                                           verify_history_cut=history_cut))
        assert split.checkpoint_split(live, snapshot) == CUT
        expected = split.checked_snapshot(snapshot, CUT)
        assert split.restore_split(snapshot, restored, CUT) == TOKEN
        assert split.snapshot_receipt(restored, CUT) == expected
        assert set(path.name for path in restored.iterdir()) == set(split.NAMES)
        unchanged(snapshot, expected)
        count += 1

        output = base / "backup-failure"
        original_backup = split.backup_role

        def fail_second_backup(root, stage, role):
            if role == "knowledge":
                raise OSError("injected backup failure")
            original_backup(root, stage, role)

        with patch.object(split, "backup_role", fail_second_backup):
            fail(lambda: split.checkpoint_split(live, output), OSError, "injected backup failure")
        no_stage(base, output)
        count += 1

        output = base / "checkpoint-verification-failure"
        with patch.object(split, "verify_cut", side_effect=ValueError("injected verification failure")):
            fail(lambda: split.checkpoint_split(live, output), ValueError, "injected verification failure")
        no_stage(base, output)
        count += 1

        output = base / "changed-binding"

        def change_binding(root, stage, role):
            original_backup(root, stage, role)
            if role == "knowledge":
                (live / split.MANIFEST).write_bytes(b"changed binding")

        try:
            with patch.object(split, "backup_role", change_binding):
                fail(lambda: split.checkpoint_split(live, output), ValueError, "changed")
        finally:
            (live / split.MANIFEST).write_bytes(TOKEN)
        no_stage(base, output)
        count += 1

        output = base / "copy-failure"
        original_copy = split.audit._copy_marker

        def fail_second_copy(source, destination):
            if source.name == "knowledge.db":
                raise OSError("injected copy failure")
            original_copy(source, destination)

        with patch.object(split.audit, "_copy_marker", fail_second_copy):
            fail(lambda: split.restore_split(snapshot, output, CUT), OSError, "injected copy failure")
        no_stage(base, output)
        unchanged(snapshot, expected)
        count += 1

        output = base / "restore-verification-failure"
        with patch.object(split, "verify_cut", side_effect=ValueError("injected verification failure")):
            fail(lambda: split.restore_split(snapshot, output, CUT), ValueError, "injected verification failure")
        no_stage(base, output)
        unchanged(snapshot, expected)
        count += 1

        output = base / "changed-receipt"
        receipt = snapshot / split.RECEIPT
        saved_receipt = receipt.read_bytes()

        def change_receipt(source, destination):
            original_copy(source, destination)
            if source.name == "knowledge.db":
                receipt.write_bytes(saved_receipt + b"changed")

        try:
            with patch.object(split.audit, "_copy_marker", change_receipt):
                fail(lambda: split.restore_split(snapshot, output, CUT), ValueError, "receipt or file images")
        finally:
            receipt.write_bytes(saved_receipt)
        no_stage(base, output)
        unchanged(snapshot, expected)
        count += 1

        output = base / "wrong-cut"
        fail(lambda: split.restore_split(snapshot, output, (0, CUT[1])), ValueError, "receipt or file images")
        no_stage(base, output)
        count += 1

        output = base / "extra-inventory"
        extra = snapshot / "unexpected"
        extra.write_bytes(b"not in the seal")
        try:
            fail(lambda: split.restore_split(snapshot, output, CUT), ValueError, "unexpected inventory")
        finally:
            extra.unlink()
        no_stage(base, output)
        count += 1

        output = base / "sidecar"
        sidecar = snapshot / "episodic.db-wal"
        sidecar.write_bytes(b"unsealed sidecar")
        try:
            fail(lambda: split.restore_split(snapshot, output, CUT), ValueError, "unexpected inventory")
        finally:
            sidecar.unlink()
        no_stage(base, output)
        count += 1

        output = base / "occupied"
        output.mkdir()
        (output / "keep").write_bytes(b"old destination")
        fail(lambda: split.restore_split(snapshot, output, CUT), FileExistsError)
        assert {p.name for p in output.iterdir()} == {"keep"}
        assert (output / "keep").read_bytes() == b"old destination"
        assert not list(base.glob(".r2-split-*"))
        count += 1

        output = snapshot / "nested"
        fail(lambda: split.restore_split(snapshot, output, CUT), ValueError, "outside the source")
        no_stage(snapshot, output)
        count += 1

        alias = base / "alias"
        alias.symlink_to(base, target_is_directory=True)
        fail(lambda: split.restore_split(snapshot, alias / "via-link", CUT), OSError, "symlinked")
        no_stage(base, base / "via-link")
        count += 1

        output = base / "late-destination"
        original_rename = split.audit._rename_new_directory

        def late_destination(source, destination):
            destination.mkdir()
            (destination / "keep").write_bytes(b"late arrival")
            original_rename(source, destination)

        with patch.object(split.audit, "_rename_new_directory", late_destination):
            fail(lambda: split.restore_split(snapshot, output, CUT), FileExistsError)
        assert {p.name for p in output.iterdir()} == {"keep"}
        assert (output / "keep").read_bytes() == b"late arrival"
        assert not list(base.glob(".r2-split-*"))
        count += 1

        output = base / "final-sync-failure"
        original_sync = split.audit._sync_directory

        def fail_final_sync(path):
            if path == base:
                raise OSError("injected final parent sync failure")
            original_sync(path)

        with patch.object(split.audit, "_sync_directory", fail_final_sync):
            fail(lambda: split.checkpoint_split(live, output), OSError, "final parent sync failure")
        assert split.checked_snapshot(output, CUT) == expected
        assert not list(base.glob(".r2-split-*"))
        count += 1

        parent, moved = base / "parent", base / "moved"
        parent.mkdir()
        output = parent / "result"

        def replace_parent():
            with split.staged_split(snapshot, output) as stage:
                (stage / "partial").write_bytes(b"original private stage")
                parent.rename(moved)
                parent.mkdir()
                replacement = parent / stage.name
                replacement.mkdir()
                (replacement / "keep").write_bytes(b"unrelated replacement")

        fail(replace_parent, ValueError, "parent changed")
        assert not list(moved.iterdir()) and not output.exists()
        replacement, = parent.glob(".r2-split-*")
        assert (replacement / "keep").read_bytes() == b"unrelated replacement"
        count += 1
        unchanged(snapshot, expected)
    return count


if __name__ == "__main__":
    total = sum(run_journal(journal) for journal in ("DELETE", "WAL"))
    print(f"paired checkpoint publication: {total}/{total} cases passed")
