"""Verify native compatibility receipts with real SQLite and provision owner.

The five payload tables are deliberately synthetic; this does not run R2
or exercise the complete legacy/candidate executable migration matrix.
"""
import argparse
from contextlib import closing
import copy
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import tempfile
import unittest

from r2_cognitive_native_installation_receipt import (
    INITIALIZED, OWNERS, PROVISION, append_receipt, native_installation_receipt,
    preserve_native_installation,
)

REPO = Path(__file__).resolve().parents[1]


def initialize(path, required, journal="DELETE"):
    with closing(sqlite3.connect(path)) as db, db:
        assert db.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
        db.execute(f"CREATE TABLE {required}(id INTEGER PRIMARY KEY,payload TEXT)")
        db.execute(f"INSERT INTO {required} VALUES(1,'original evidence')")


def enroll(path, generation):
    with closing(sqlite3.connect(path)) as db, db:
        db.execute("CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB)")
        db.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (generation,))


class NativeInstallationReceiptTests(unittest.TestCase):
    provided_binary = None

    @classmethod
    def setUpClass(cls):
        if cls.provided_binary is not None:
            cls.binary = cls.provided_binary.resolve(strict=True)
            return
        temp = tempfile.TemporaryDirectory(prefix="r2-native-receipt-build-")
        cls.addClassCleanup(temp.cleanup)
        cls.binary = Path(temp.name) / "provision"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-I", str(REPO),
                        str(REPO / "tests/native_provision_receipt_runtime.c"), "-o", str(cls.binary)],
                       check=True, timeout=60)

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="r2-native-receipt-")
        self.addCleanup(temp.cleanup)
        self.workspace = Path(temp.name)
        self.root = self.workspace / "R2"
        self.root.mkdir()

    def provision(self, mode, accepted=True):
        result = subprocess.run([self.binary, self.root, mode], capture_output=True, text=True, timeout=10)
        self.assertEqual((result.returncode, result.stdout.strip()), (0, "0") if accepted else (1, "-1"))

    def complete(self):
        self.provision("fresh")
        for name, table in OWNERS.items():
            initialize(self.root / name, table)
        self.provision("finish")
        return native_installation_receipt(self.workspace)

    def test_actual_fresh_legacy_and_complete_reservation_modes(self):
        for journal in ("DELETE", "WAL"):
            for mode in ("fresh", "legacy", "complete"):
                with self.subTest(journal=journal, mode=mode), tempfile.TemporaryDirectory() as tmp:
                    self.workspace = Path(tmp)
                    self.root = self.workspace / "R2"
                    self.root.mkdir()
                    original = {}
                    for i, (name, table) in enumerate(OWNERS.items()):
                        if mode == "complete" or (mode == "legacy" and i == 0):
                            initialize(self.root / name, table, journal)
                            original[name] = (self.root / name).read_bytes()
                    self.provision(mode)
                    for name, table in OWNERS.items():
                        if name not in original:
                            initialize(self.root / name, table, journal)
                    with self.assertRaises((ValueError, FileNotFoundError)):
                        native_installation_receipt(self.workspace)
                    self.provision("finish")
                    evidence = native_installation_receipt(self.workspace)
                    self.assertEqual(set(evidence["owners"]), set(OWNERS))
                    for name, image in original.items():
                        self.assertEqual((self.root / name).read_bytes(), image)
                    repeated = native_installation_receipt(self.workspace)
                    preserve_native_installation(evidence, repeated, mode)
                    for name, owner in evidence["owners"].items():
                        self.assertEqual(repeated["owners"][name]["schema_sha256"], owner["schema_sha256"])
                        self.assertEqual(repeated["owners"][name]["sidecars_before_readback"],
                                         owner["sidecars_after_readback"])
                    for name, image in original.items():
                        self.assertEqual((self.root / name).read_bytes(), image)

    def test_schema_migration_and_new_generation_preserve_existing_installation(self):
        original = self.complete()
        memory = self.root / "r2_memory.db"
        with closing(sqlite3.connect(memory)) as db, db:
            db.execute("ALTER TABLE memories ADD COLUMN extra TEXT")
        enroll(memory, b"a" * 16)
        current = native_installation_receipt(self.workspace)
        preserve_native_installation(original, current, "upgrade")
        self.assertNotEqual(original["owners"][memory.name]["schema_sha256"],
                            current["owners"][memory.name]["schema_sha256"])
        self.assertEqual(current["owners"][memory.name]["generation"], (b"a" * 16).hex())
        for name, table in OWNERS.items():
            with closing(sqlite3.connect(self.root / name)) as db:
                self.assertEqual(db.execute(f"SELECT id,payload FROM {table}").fetchall(), [(1, "original evidence")])
        preserve_native_installation(current, native_installation_receipt(self.workspace), "rollback")

    def test_replaced_owner_file_refused_even_with_identical_bytes(self):
        original = self.complete()
        path = self.root / "r2_rewards.db"
        previous = path.with_name("old-rewards")
        path.rename(previous)
        shutil.copyfile(previous, path)
        self.assertEqual(previous.read_bytes(), path.read_bytes())
        current = native_installation_receipt(self.workspace)
        with self.assertRaisesRegex(ValueError, "native owner file replaced"):
            preserve_native_installation(original, current, "rollback")

    def test_missing_owner_and_wrong_table_never_pass(self):
        self.complete()
        path = self.root / "r2_fridge.db"
        saved = path.with_name("saved")
        path.rename(saved)
        with self.assertRaises(FileNotFoundError):
            native_installation_receipt(self.workspace)
        self.assertFalse(path.exists())
        saved.rename(path)
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("ALTER TABLE r2_fridge_items RENAME TO wrong")
        with self.assertRaisesRegex(ValueError, "native owner table missing"):
            native_installation_receipt(self.workspace)

    def test_generation_loss_and_corruption_never_pass(self):
        self.complete()
        path = self.root / "r2_memory.db"
        enroll(path, b"a" * 16)
        original = native_installation_receipt(self.workspace)
        for value in (b"b" * 16, b"\0" * 16, b"short"):
            with self.subTest(value=value):
                with closing(sqlite3.connect(path)) as db, db:
                    db.execute("UPDATE r2_ci_store_identity SET generation=?", (value,))
                if len(value) == 16 and any(value):
                    current = native_installation_receipt(self.workspace)
                    with self.assertRaisesRegex(ValueError, "generation lost or changed"):
                        preserve_native_installation(original, current, "upgrade")
                else:
                    with self.assertRaisesRegex(ValueError, "native generation differs"):
                        native_installation_receipt(self.workspace)
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("DROP TABLE r2_ci_store_identity")
        with self.assertRaisesRegex(ValueError, "generation lost or changed"):
            preserve_native_installation(original, native_installation_receipt(self.workspace), "rollback")

    def test_marker_and_unfinished_provisioning_refusal(self):
        original = self.complete()
        marker = self.root / INITIALIZED
        marker.write_bytes(b"changed marker")
        with self.assertRaisesRegex(ValueError, "initialized native witness replaced or changed"):
            preserve_native_installation(original, native_installation_receipt(self.workspace), "upgrade")
        marker.write_bytes(b"")
        preserve_native_installation(original, native_installation_receipt(self.workspace), "upgrade")
        for name in PROVISION:
            pending = self.root / name
            pending.touch()
            try:
                with self.assertRaisesRegex(ValueError, "provisioning did not finish"):
                    native_installation_receipt(self.workspace)
            finally:
                pending.unlink()
        saved = self.root / "saved-marker"
        marker.rename(saved)
        marker.touch()
        with self.assertRaisesRegex(ValueError, "initialized native witness replaced or changed"):
            preserve_native_installation(original, native_installation_receipt(self.workspace), "upgrade")

    def test_invalid_owner_sidecars_and_hardlinks_never_pass(self):
        self.complete()
        path = self.root / "r2_memory.db"
        alias = self.root / "alias"
        os.link(path, alias)
        with self.assertRaisesRegex(ValueError, "invalid native installation file"):
            native_installation_receipt(self.workspace)
        alias.unlink()
        sidecar = self.root / "r2_memory.db-wal"
        sidecar.symlink_to(self.root / "missing")
        with self.assertRaisesRegex(ValueError, "invalid native installation file"):
            native_installation_receipt(self.workspace)
        self.assertTrue(sidecar.is_symlink())
        self.assertFalse((self.root / "missing").exists())

    def test_evidence_retains_earlier_stage_and_rejects_partial_receipts(self):
        original = self.complete()
        partial = copy.deepcopy(original)
        del partial["owners"]["r2_rewards.db"]
        with self.assertRaisesRegex(ValueError, "incomplete native owner evidence"):
            preserve_native_installation(original, partial, "upgrade")
        with self.assertRaisesRegex(ValueError, "incomplete prior native owner evidence"):
            preserve_native_installation(partial, original, "upgrade")
        path = self.workspace / "evidence.jsonl"
        records = [{"stage": "legacy", "status": "passed", "native_installation": original},
                   {"stage": "upgrade", "status": "failed", "message": "injected failure"}]
        for record in records:
            append_receipt(path, record)
        self.assertEqual([json.loads(line) for line in path.read_text().splitlines()], records)


    def test_native_reservation_never_recreates_missing_reserved_owner(self):
        self.provision("fresh")
        path = self.root / "r2_fridge.db"
        saved = self.root / "saved-fridge"
        path.rename(saved)
        self.provision("fresh", accepted=False)
        self.assertFalse(path.exists())
        self.provision("finish", accepted=False)
        saved.rename(path)
        self.provision("fresh")
        for name, table in OWNERS.items():
            initialize(self.root / name, table)
        self.provision("finish")
        self.assertEqual(set(native_installation_receipt(self.workspace)["owners"]), set(OWNERS))

    def test_prior_cognitive_witness_refuses_fresh_native_provision(self):
        for name in (".r2-cognitive-set-v1", ".r2-cognitive-set-v1.pending"):
            witness = self.root / name
            witness.write_bytes(b"original witness")
            self.provision("fresh", accepted=False)
            self.assertEqual(witness.read_bytes(), b"original witness")
            self.assertEqual(list(self.root.iterdir()), [witness])
            witness.unlink()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--binary", type=Path)
    args, unittest_args = parser.parse_known_args()
    NativeInstallationReceiptTests.provided_binary = args.binary
    unittest.main(argv=[__file__, *unittest_args])
