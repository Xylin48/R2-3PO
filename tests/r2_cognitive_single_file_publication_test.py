"""Real single-file assembly publication on private synthetic role schemas."""
from contextlib import closing
import os
import shutil
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

import r2_cognitive_single_file as single
from r2_cognitive_single_file_test import fixture


class SingleFilePublicationTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="r2-single-publication-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source, self.snapshot, self.destination = (self.root / name for name in ("source", "sealed", "out"))
        paths = {f"Cognitive/{role}.db": self.source / f"Cognitive/{role}.db" for role in single.ROLES}
        (self.source / "Cognitive").mkdir(parents=True)
        self.destination.mkdir()
        for role, path in zip(single.ROLES, paths.values()):
            with closing(fixture(role)) as src, closing(sqlite3.connect(path)) as dst:
                src.backup(dst)
        single.audit.create_snapshot_set(self.source, self.snapshot, cognitive_paths=paths)
        self.manifest = single.audit.verify_snapshot_manifest(self.snapshot)
        self.output = self.destination / "prototype.db"

    def unchanged(self):
        self.assertEqual(single.audit.verify_snapshot_manifest(self.snapshot), self.manifest)
        self.assertEqual(list(self.destination.glob(".r2-layout-*")), [])

    def test_publication_produces_only_complete_standalone_file(self):
        result = single.from_snapshot(self.snapshot, self.output)
        self.assertEqual(result["source_manifest_sha256"], self.manifest["manifest_sha256"])
        self.assertEqual(list(self.destination.iterdir()), [self.output])
        self.assertEqual(self.output.stat().st_nlink, 1)
        with closing(sqlite3.connect(self.output.as_uri() + "?mode=ro", uri=True)) as db:
            single.check_integrity(db)
            self.assertEqual(single.physical_catalog_digest(db).hex(), result["physical_catalog_sha256"])
        before = self.output.read_bytes()
        with self.assertRaisesRegex(ValueError, "new non-symlink"):
            single.from_snapshot(self.snapshot, self.output)
        self.assertEqual(self.output.read_bytes(), before)
        self.unchanged()

    def test_every_existing_sidecar_refused_before_assembly(self):
        for suffix in ("-wal", "-shm", "-journal"):
            with self.subTest(suffix=suffix):
                path = Path(str(self.output) + suffix)
                path.write_bytes(b"unrelated SQLite file")
                try:
                    with patch.object(single, "build", side_effect=AssertionError("unexpected assembly")):
                        with self.assertRaisesRegex(FileExistsError, "output SQLite path already exists"):
                            single.from_snapshot(self.snapshot, self.output)
                    self.assertFalse(self.output.exists())
                    self.assertEqual(path.read_bytes(), b"unrelated SQLite file")
                    self.unchanged()
                finally:
                    path.unlink()

    def test_dangling_sidecar_and_main_symlink_are_refused(self):
        dangling = self.destination / "missing"
        sidecar = Path(str(self.output) + "-wal")
        sidecar.symlink_to(dangling)
        with self.assertRaises(FileExistsError):
            single.from_snapshot(self.snapshot, self.output)
        self.assertTrue(sidecar.is_symlink())
        self.assertFalse(dangling.exists())
        sidecar.unlink()
        self.output.symlink_to(dangling)
        with self.assertRaisesRegex(ValueError, "new non-symlink"):
            single.from_snapshot(self.snapshot, self.output)
        self.assertTrue(self.output.is_symlink())
        self.assertFalse(dangling.exists())
        self.unchanged()

    def test_late_sidecar_never_becomes_part_of_published_database(self):
        sidecar = Path(str(self.output) + "-journal")
        original = single.build

        def build(*args):
            result = original(*args)
            sidecar.write_bytes(b"late unrelated journal")
            return result

        with patch.object(single, "build", build):
            with self.assertRaisesRegex(FileExistsError, "output SQLite path already exists"):
                single.from_snapshot(self.snapshot, self.output)
        self.assertFalse(self.output.exists())
        self.assertEqual(sidecar.read_bytes(), b"late unrelated journal")
        self.unchanged()

    def test_destination_directory_lock_covers_actual_assembly(self):
        with single.audit._exclusive_native_directory(self.destination):
            with self.assertRaisesRegex(OSError, "directory is in use"):
                single.from_snapshot(self.snapshot, self.output)
        self.assertFalse(self.output.exists())
        original = single.build
        checked = []

        def build(*args):
            with self.assertRaisesRegex(OSError, "directory is in use"):
                with single.audit._exclusive_native_directory(self.destination):
                    self.fail("second cooperating writer acquired destination")
            checked.append(True)
            return original(*args)

        with patch.object(single, "build", build):
            single.from_snapshot(self.snapshot, self.output)
        self.assertEqual(checked, [True])
        with single.audit._exclusive_native_directory(self.destination):
            pass
        self.unchanged()

    def test_parent_sync_failure_retains_published_complete_file(self):
        original = os.fsync
        identity = self.destination.stat()

        def fsync(fd):
            info = os.fstat(fd)
            if (info.st_dev, info.st_ino) == (identity.st_dev, identity.st_ino):
                raise OSError("injected parent sync failure")
            return original(fd)

        with patch.object(single.os, "fsync", fsync):
            with self.assertRaisesRegex(OSError, "prototype published"):
                single.from_snapshot(self.snapshot, self.output)
        self.assertTrue(self.output.is_file())
        with closing(sqlite3.connect(self.output.as_uri() + "?mode=ro", uri=True)) as db:
            single.check_integrity(db)
        self.unchanged()


    def test_replaced_parent_never_redirects_publication_or_cleanup(self):
        original = single.build
        moved = self.root / "moved-parent"
        replacements = []

        def build(*args):
            result = original(*args)
            stage, = self.destination.glob(".r2-layout-*")
            self.destination.rename(moved)
            self.destination.mkdir()
            replacement = self.destination / stage.name
            replacement.mkdir()
            (replacement / "keep").write_bytes(b"unrelated replacement")
            replacements.append(replacement)
            return result

        with patch.object(single, "build", build):
            with self.assertRaisesRegex(OSError, "directory identity changed"):
                single.from_snapshot(self.snapshot, self.output)
        self.assertFalse(self.output.exists())
        self.assertEqual(list(moved.iterdir()), [])
        self.assertEqual((replacements[0] / "keep").read_bytes(), b"unrelated replacement")
        shutil.rmtree(replacements[0])
        self.unchanged()

    def test_replaced_stage_is_not_removed_by_cleanup(self):
        original = single.build
        moved = self.destination / "moved-stage"
        replacements = []

        def build(*args):
            result = original(*args)
            stage, = self.destination.glob(".r2-layout-*")
            stage.rename(moved)
            stage.mkdir()
            (stage / "keep").write_bytes(b"unrelated stage")
            replacements.append(stage)
            return result

        with patch.object(single, "build", build):
            with self.assertRaisesRegex(ValueError, "cleanup refused"):
                single.from_snapshot(self.snapshot, self.output)
        self.assertFalse(self.output.exists())
        self.assertTrue((moved / "prototype.db").is_file())
        self.assertEqual((replacements[0] / "keep").read_bytes(), b"unrelated stage")
        shutil.rmtree(replacements[0])
        shutil.rmtree(moved)
        self.unchanged()


    def test_original_unresolved_trigger_cannot_acquire_cross_role_table(self):
        with closing(sqlite3.connect(self.source / "Cognitive/workspace.db")) as db:
            db.execute("CREATE TRIGGER bad AFTER INSERT ON workspace_rows "
                       "BEGIN INSERT INTO index_only VALUES(new.payload); END")
        with closing(sqlite3.connect(self.source / "Cognitive/index.db")) as db:
            db.execute("CREATE TABLE index_only(payload TEXT)")
        snapshot = self.root / "unresolved"
        paths = {f"Cognitive/{role}.db": self.source / f"Cognitive/{role}.db" for role in single.ROLES}
        single.audit.create_snapshot_set(self.source, snapshot, cognitive_paths=paths)
        sealed = single.audit.verify_snapshot_manifest(snapshot)
        with patch.object(single, "build", side_effect=AssertionError("unexpected assembly")):
            with self.assertRaisesRegex(ValueError, "unverified program operations"):
                single.from_snapshot(snapshot, self.output)
        self.assertFalse(self.output.exists())
        self.assertEqual(single.audit.verify_snapshot_manifest(snapshot), sealed)
        self.unchanged()

    def test_unexpected_merged_program_is_refused_before_publication(self):
        original = single.build

        def build(sources, dest, seal):
            report = original(sources, dest, seal)
            dest.executescript("CREATE TABLE unexpected(payload TEXT); "
                               "CREATE TRIGGER surprise AFTER INSERT ON workspace_rows "
                               "BEGIN INSERT INTO unexpected VALUES(new.payload); END;")
            return report

        with patch.object(single, "build", build):
            with self.assertRaisesRegex(ValueError, "merged catalog compiled_accesses"):
                single.from_snapshot(self.snapshot, self.output)
        self.assertFalse(self.output.exists())
        self.unchanged()

    def test_role_local_fk_renaming_respects_sqlite_identifier_case(self):
        with closing(sqlite3.connect(self.source / "Cognitive/workspace.db")) as db:
            db.execute("CREATE TABLE case_child(manifest BLOB REFERENCES CI_EXTENDED_MANIFEST_V1(id))")
        snapshot = self.root / "case-source"
        paths = {f"Cognitive/{role}.db": self.source / f"Cognitive/{role}.db" for role in single.ROLES}
        single.audit.create_snapshot_set(self.source, snapshot, cognitive_paths=paths)
        report = single.from_snapshot(snapshot, self.output)
        self.assertFalse(report["production_equivalence_proven"])
        with closing(sqlite3.connect(self.output.as_uri() + "?mode=ro", uri=True)) as db:
            self.assertEqual(db.execute("PRAGMA foreign_key_list(case_child)").fetchone()[2],
                             "r2w_ci_extended_manifest_v1")
        self.unchanged()


    def test_closed_candidate_readback_rejects_changed_metadata_and_rows(self):
        original = single.build
        cases = (
            ("UPDATE r2_ci_layout_source_v1 SET manifest=zeroblob(32)", "catalog or source seal differs"),
            ("UPDATE r2_ci_layout_roles_v1 SET source_schema=zeroblob(32) WHERE role='queue'",
             "source schema identity differs"),
            ("UPDATE ci_queue_meta SET token=randomblob(16)", "lineage differs"),
            ("CREATE TABLE isolated_extra(id INTEGER)", "catalog or source seal differs"),
            ("DELETE FROM workspace_rows WHERE _rowid_=99", "copied rows differ"),
            ("UPDATE workspace_rows SET payload='changed' WHERE _rowid_=99", "copied rows differ"),
            ("UPDATE sqlite_sequence SET seq=999 WHERE name='workspace_sequence'",
             "allocation sequence differs"),
        )
        for statement, reason in cases:
            with self.subTest(statement=statement):
                def build(sources, dest, seal):
                    report = original(sources, dest, seal)
                    dest.execute(statement)
                    dest.commit()
                    return report

                with patch.object(single, "build", build):
                    with self.assertRaisesRegex(ValueError, reason):
                        single.from_snapshot(self.snapshot, self.output)
                self.assertFalse(self.output.exists())
                self.unchanged()

    def test_closed_candidate_rejects_reordered_role_local_trigger(self):
        original = single.build

        def build(sources, dest, seal):
            report = original(sources, dest, seal)
            siblings = [(name, ddl) for kind, name, owner, ddl in single.objects(dest)
                        if kind == "trigger" and owner == "r2w_ci_extended_frame_v1"]
            self.assertGreater(len(siblings), 1)
            name, ddl = siblings[0]
            dest.execute(f"DROP TRIGGER main.{single.identifier(name)}")
            dest.execute(ddl)
            dest.commit()
            self.assertEqual(single.physical_catalog_digest(dest).hex(),
                             report["physical_catalog_sha256"])
            return report

        with patch.object(single, "build", build):
            with self.assertRaisesRegex(ValueError, "reopened prototype trigger order differs"):
                single.from_snapshot(self.snapshot, self.output)
        self.assertFalse(self.output.exists())
        self.unchanged()

    def test_assembly_report_is_not_the_external_source_authority(self):
        original = single.build
        for field, value in (("source_manifest_sha256", "00" * 32),
                             ("source_schema_sha256", {}),
                             ("lineage", []),
                             ("rows_by_table", {})):
            with self.subTest(field=field):
                def build(sources, dest, seal):
                    return {**original(sources, dest, seal), field: value}

                with patch.object(single, "build", build):
                    reason = "row count differs" if field == "rows_by_table" else "independent source identity"
                    with self.assertRaisesRegex(ValueError, reason):
                        single.from_snapshot(self.snapshot, self.output)
                self.assertFalse(self.output.exists())
                self.unchanged()


if __name__ == "__main__":
    unittest.main()
