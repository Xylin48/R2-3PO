import contextlib
import fcntl
import importlib.util
import io
import json
import os
import shutil
import sqlite3
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "audit_r2_databases.py"
SPEC = importlib.util.spec_from_file_location("audit_r2_databases", SCRIPT)
audit = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(audit)


class DatabasePreflightTests(unittest.TestCase):
    def test_audit_is_read_only_and_finds_legacy_marker(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "r2_fridge.db"
            db = sqlite3.connect(path)
            db.execute(
                "CREATE TABLE r2_fridge_items "
                "(name TEXT, description TEXT, quantity INTEGER)"
            )
            db.execute(
                "INSERT INTO r2_fridge_items VALUES (?, ?, ?)",
                ("burger", audit.LEGACY_PHANTOM_DESCRIPTION, 1),
            )
            db.commit()
            db.close()
            before = path.read_bytes()

            result = audit.audit_database(path)

            self.assertEqual(result["integrity"], ["ok"])
            self.assertEqual(
                result["legacy_phantom_food_records"],
                [{"table": "r2_fridge_items", "rows": 1}],
            )
            self.assertEqual(path.read_bytes(), before)
            db = sqlite3.connect(path)
            self.assertEqual(
                db.execute("SELECT quantity FROM r2_fridge_items").fetchone()[0], 1
            )
            db.close()

    def test_snapshot_is_consistent_and_never_overwrites_existing_file(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "r2_fridge.db"
            snapshot = root / "snapshots" / "r2_fridge.db"
            db = sqlite3.connect(source)
            db.execute("CREATE TABLE stock (name TEXT, quantity INTEGER)")
            db.execute("INSERT INTO stock VALUES ('apple', 3)")
            db.commit()
            db.close()
            original = source.read_bytes()
            snapshot.parent.mkdir()

            audit.snapshot_database(source, snapshot)

            self.assertEqual(source.read_bytes(), original)
            copied = sqlite3.connect(snapshot)
            self.assertEqual(copied.execute("SELECT quantity FROM stock").fetchone()[0], 3)
            copied.close()
            with self.assertRaises(FileExistsError):
                audit.snapshot_database(source, snapshot)

    def test_snapshot_is_private_and_existing_set_is_refused_before_partial_copy(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            snapshot_dir = Path(directory) / "snapshots"
            root.mkdir()
            source = root / "r2_reality.db"
            db = sqlite3.connect(source)
            db.execute("CREATE TABLE safe (value TEXT)")
            db.execute("INSERT INTO safe VALUES ('source')")
            db.commit()
            db.close()

            snapshot_dir.mkdir()
            stale = snapshot_dir / "r2_fridge.db"
            stale.write_text("preserve me", encoding="utf-8")
            with self.assertRaises(FileExistsError):
                audit.create_snapshot_set(root, snapshot_dir)

            self.assertFalse((snapshot_dir / "r2_reality.db").exists())
            self.assertEqual(stale.read_text(encoding="utf-8"), "preserve me")

            stale.unlink()
            created = audit.create_snapshot_set(root, snapshot_dir)
            self.assertEqual(created, [snapshot_dir / "r2_reality.db"])
            self.assertEqual(stat.S_IMODE(created[0].stat().st_mode) & 0o077, 0)
            snapshot = sqlite3.connect(created[0])
            self.assertEqual(snapshot.execute("SELECT value FROM safe").fetchone()[0], "source")
            snapshot.close()

    def test_snapshot_refuses_leftover_sidecars_before_copying_any_database(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            source = root / "r2_reality.db"
            sqlite3.connect(source).close()
            destination = Path(directory) / "snapshots"
            destination.mkdir()
            for suffix in ("-wal", "-shm", "-journal"):
                with self.subTest(suffix=suffix):
                    stale = destination / ("r2_fridge.db" + suffix)
                    stale.write_bytes(b"preserve this file")
                    with self.assertRaisesRegex(FileExistsError, stale.name):
                        audit.create_snapshot_set(root, destination)
                    with self.assertRaisesRegex(FileExistsError, stale.name):
                        audit.snapshot_database(source, destination / "r2_fridge.db")
                    self.assertEqual(stale.read_bytes(), b"preserve this file")
                    self.assertEqual(list(destination.iterdir()), [stale])
                    stale.unlink()

    def test_snapshot_copies_committed_wal_rows(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "source.db"
            destination = Path(directory) / "snapshot.db"
            with contextlib.closing(sqlite3.connect(source)) as writer:
                writer.execute("PRAGMA journal_mode=WAL")
                writer.execute("PRAGMA wal_autocheckpoint=0")
                writer.execute("CREATE TABLE memory(value TEXT)")
                writer.execute("INSERT INTO memory VALUES ('committed')")
                writer.commit()
                wal = source.with_name(source.name + "-wal")
                before = wal.read_bytes()

                audit.snapshot_database(source, destination)

                self.assertEqual(wal.read_bytes(), before)
                with contextlib.closing(sqlite3.connect(destination)) as copy:
                    self.assertEqual(copy.execute("SELECT value FROM memory").fetchall(),
                                     [("committed",)])

    def test_hot_rollback_journal_is_preserved_until_detached_recovery(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            source = parent / "source"
            source.mkdir()
            memory = source / "r2_memory.db"
            original = [(i, b"A" * 3500) for i in range(1, 65)]
            with contextlib.closing(sqlite3.connect(memory)) as db, db:
                db.execute("PRAGMA journal_mode=DELETE")
                db.execute("CREATE TABLE memories(id INTEGER PRIMARY KEY, value BLOB)")
                db.executemany("INSERT INTO memories VALUES(?,?)", original)
            # A separate process exits without rollback or close. Small cache
            # and enough dirty pages force SQLite to spill uncommitted pages.
            child = (
                "import os, sqlite3, sys\n"
                "db = sqlite3.connect(sys.argv[1])\n"
                "db.execute('PRAGMA journal_mode=DELETE')\n"
                "db.execute('PRAGMA synchronous=FULL')\n"
                "db.execute('PRAGMA cache_size=5')\n"
                "db.execute('PRAGMA cache_spill=ON')\n"
                "db.execute('BEGIN IMMEDIATE')\n"
                "db.execute('UPDATE memories SET value=?', (b'B'*3500,))\n"
                "os._exit(0)\n"
            )
            subprocess.run([sys.executable, "-c", child, str(memory)], check=True, timeout=15)
            journal = memory.with_name(memory.name + "-journal")
            before = {path: path.read_bytes() for path in (memory, journal)}
            self.assertEqual(before[journal][:8], bytes.fromhex("d9d505f920a163d7"))
            self.assertIn(b"B" * 100, before[memory])
            report = audit.audit_database(memory)
            self.assertIn("hot rollback journal recovery", report["error"])
            sealed = parent / "unrecovered"
            with self.assertRaisesRegex(sqlite3.OperationalError, "hot rollback journal recovery"):
                audit.create_snapshot_set(source, sealed)
            self.assertEqual(list(sealed.iterdir()), [])
            self.assertEqual({path: path.read_bytes() for path in before}, before)

            # Only the disposable copy receives SQLite's ordinary recovery.
            # This is an acceptance fixture, not automatic live recovery.
            recovered = parent / "recovered"
            recovered.mkdir()
            for path in before:
                shutil.copyfile(path, recovered / path.name)
            with contextlib.closing(sqlite3.connect(recovered / memory.name)) as db:
                self.assertEqual(db.execute("SELECT id,value FROM memories ORDER BY id").fetchall(), original)
                self.assertEqual(db.execute("PRAGMA integrity_check").fetchone()[0], "ok")
            self.assertFalse((recovered / journal.name).exists())
            good = parent / "sealed"
            audit.create_snapshot_set(recovered, good)
            self.assertEqual(audit.verify_snapshot_manifest(good)["status"], "verified")
            self.assertEqual({path: path.read_bytes() for path in before}, before)

    def test_snapshot_stops_retrying_a_locked_source_and_removes_partial_file(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "r2_fridge.db"
            destination = root / "snapshots"
            sqlite3.connect(root / "r2_reality.db").close()
            with contextlib.closing(sqlite3.connect(source)) as writer:
                writer.execute("CREATE TABLE stock(value TEXT)")
                writer.execute("BEGIN EXCLUSIVE")
                with patch.object(audit.time, "monotonic", side_effect=[0.0, 3.0]):
                    with self.assertRaisesRegex(sqlite3.OperationalError, "remained locked"):
                        audit.create_snapshot_set(root, destination)
                self.assertEqual(list(destination.iterdir()), [])
                writer.rollback()

            created = audit.create_snapshot_set(root, destination)
            self.assertEqual([path.name for path in created], ["r2_reality.db", "r2_fridge.db"])
            for snapshot in created:
                self.assertEqual(audit.audit_database(snapshot)["integrity"], ["ok"])

    def test_snapshot_directory_symlink_is_rejected_before_copy(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            root = base / "source"
            root.mkdir()
            sqlite3.connect(root / "r2_memory.db").close()
            external = base / "outside"
            external.mkdir()
            destination = base / "snapshots"
            destination.symlink_to(external, target_is_directory=True)

            with self.assertRaisesRegex(OSError, "symlinked snapshot destination"):
                audit.create_snapshot_set(root, destination)
            self.assertEqual(list(external.iterdir()), [])

    def test_symlinked_optional_snapshot_parent_cannot_redirect_private_data(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            root = base / "source"
            state = root / "Devices" / "GameBoyAdvance" / "State"
            state.mkdir(parents=True)
            sqlite3.connect(state / "console_state.db").close()
            destination = base / "snapshots"
            destination.mkdir()
            external = base / "outside"
            external.mkdir()
            (destination / "Devices").symlink_to(external, target_is_directory=True)

            with self.assertRaisesRegex(OSError, "symlinked snapshot destination"):
                audit.create_snapshot_set(root, destination)
            self.assertFalse((external / "GameBoyAdvance").exists())
            self.assertFalse((destination / "Devices" / "GameBoyAdvance").exists())

    def test_empty_database_is_valid_and_missing_files_are_not_created(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            db_path = root / "r2_reality.db"
            sqlite3.connect(db_path).close()

            report = audit.audit_root(root)

            self.assertEqual(report["databases"]["r2_reality.db"]["integrity"], ["ok"])
            self.assertIn("r2_fridge.db", report["summary"]["missing"])
            self.assertFalse((root / "r2_fridge.db").exists())
            self.assertFalse((root / "r2_memory.db").exists())

    def test_database_symlinks_are_rejected_without_following_or_copying(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            outside = Path(directory) / "outside.db"
            db = sqlite3.connect(outside)
            db.execute("CREATE TABLE private_data (value TEXT)")
            db.execute("INSERT INTO private_data VALUES ('must not be copied')")
            db.commit()
            db.close()

            original = outside.read_bytes()
            linked = root / "r2_memory.db"
            linked.symlink_to(outside)
            report = audit.audit_database(linked)
            self.assertTrue(report["exists"])
            self.assertIn("symlink", report["error"])

            snapshots = Path(directory) / "snapshots"
            with self.assertRaises(OSError):
                audit.create_snapshot_set(root, snapshots)
            self.assertFalse((snapshots / "r2_memory.db").exists())
            self.assertEqual(outside.read_bytes(), original)

    def test_corrupt_or_non_sqlite_file_is_reported_as_error(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "r2_memory.db"
            path.write_bytes(b"this is not a SQLite database")

            report = audit.audit_database(path)

            self.assertTrue(report["exists"])
            self.assertIsNotNone(report["error"])


    def _cognitive_set(self, root):
        paths = {name: root / ("configured-" + Path(name).name) for name in audit.COGNITIVE_DATABASES}
        w, q, i = paths.values()
        workspace, queue, target, journal = (bytes([n]) * 16 for n in range(1, 5))
        for name, path in paths.items():
            with contextlib.closing(sqlite3.connect(path)) as db, db:
                db.execute(f"PRAGMA application_id={audit.COGNITIVE_APP_IDS[name]}")
                db.execute("PRAGMA user_version=1")
                if path == w:
                    db.execute("CREATE TABLE ci_workspace_meta(id INTEGER PRIMARY KEY,store BLOB)")
                    db.execute("INSERT INTO ci_workspace_meta VALUES(1,?)", (workspace,))
                    db.execute("CREATE TABLE ci_delivery(id INTEGER PRIMARY KEY,target BLOB,journal BLOB,"
                               "done INTEGER,active INTEGER,through_id INTEGER,after_id INTEGER)")
                    db.execute("INSERT INTO ci_delivery VALUES(1,?,?,0,0,0,0)", (target,journal))
                elif path == q:
                    db.execute("CREATE TABLE ci_queue_meta(id INTEGER PRIMARY KEY,token BLOB,target BLOB)")
                    db.execute("INSERT INTO ci_queue_meta VALUES(1,?,?)", (queue,target))
                    db.execute("CREATE TABLE ci_job(id INTEGER PRIMARY KEY,generation BLOB,owner INTEGER,"
                               "native_id INTEGER,revision INTEGER,digest BLOB,observation INTEGER,method INTEGER,"
                               "state INTEGER,attempt INTEGER,episode INTEGER)")
                    db.execute("CREATE TABLE ci_formation_offer(id INTEGER PRIMARY KEY,generation BLOB,"
                               "prior_id INTEGER,turn_id INTEGER,state INTEGER,candidate INTEGER)")
                else:
                    db.execute("CREATE TABLE ci_consolidation_meta(id INTEGER PRIMARY KEY,token BLOB)")
                    db.execute("INSERT INTO ci_consolidation_meta VALUES(1,?)", (target,))
                    db.execute("CREATE TABLE ci_change_meta(id INTEGER PRIMARY KEY,token BLOB)")
                    db.execute("INSERT INTO ci_change_meta VALUES(1,?)", (journal,))
                    db.executescript("""
                        CREATE TABLE ci_change(id INTEGER PRIMARY KEY);
                        CREATE TABLE ci_source_revision(generation BLOB,owner INTEGER,native_id INTEGER,
                            observation INTEGER,revision INTEGER,known INTEGER,digest BLOB,
                            PRIMARY KEY(generation,owner,native_id));
                        CREATE TABLE ci_ref(id INTEGER PRIMARY KEY,generation BLOB,owner INTEGER,native_id INTEGER);
                        CREATE TABLE ci_episode(id INTEGER PRIMARY KEY,anchor_ref INTEGER,kind TEXT);
                        CREATE TABLE ci_member(episode_id INTEGER,ref_id INTEGER,role INTEGER);
                        CREATE TABLE ci_turn_receipt(generation BLOB,owner INTEGER,native_id INTEGER,
                            revision INTEGER,digest BLOB,method INTEGER,episode INTEGER);
                        CREATE TABLE ci_turn_scan(id INTEGER PRIMARY KEY,generation BLOB,through_id INTEGER,
                            after_id INTEGER,done INTEGER);
                        CREATE TABLE ci_turn_scan_queue(scan_id INTEGER PRIMARY KEY,queue BLOB);
                        CREATE TABLE ci_turn_feed(queue BLOB PRIMARY KEY,scan_id INTEGER);
                        CREATE TABLE ci_turn_scan_gap(scan_id INTEGER,native_id INTEGER,repaired_job INTEGER);
                        CREATE TABLE ci_formation_result(queue BLOB,offer INTEGER,generation BLOB,
                            prior_id INTEGER,turn_id INTEGER,candidate INTEGER);
                    """)
        return paths

    def test_configured_cognitive_set_snapshot_and_binding(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            for name in audit.DATABASES:
                with contextlib.closing(sqlite3.connect(root / name)) as db, db:
                    db.execute("CREATE TABLE fixture_owner(id INTEGER PRIMARY KEY)")
            paths = self._cognitive_set(root)
            marker = root / audit.INITIALIZED_MARKER
            marker.write_bytes(b"")
            before = {path: path.read_bytes() for path in paths.values()}
            snapshot = root.parent / "snapshot"
            created = audit.create_snapshot_set(root, snapshot, cognitive_paths=paths)
            self.assertEqual(len(created), 8)
            report = audit.audit_root(snapshot, cognitive_paths={name: snapshot / name for name in paths})
            self.assertEqual(report["cognitive"]["status"], "bound")
            self.assertTrue(report["initialized_marker"]["present"])
            self.assertEqual((snapshot / audit.INITIALIZED_MARKER).read_bytes(), b"")
            self.assertEqual(stat.S_IMODE((snapshot / audit.INITIALIZED_MARKER).stat().st_mode), 0o600)
            self.assertEqual({path: path.read_bytes() for path in paths.values()}, before)
            self.assertEqual(audit.audit_root(root, cognitive_paths=paths)["cognitive"], report["cognitive"])
            self.assertEqual(report["cognitive"]["witness"], "legacy_unrecorded")
            with contextlib.closing(sqlite3.connect(snapshot / audit.COGNITIVE_DATABASES[2])) as db, db:
                db.execute("CREATE TABLE ci_runtime_set_v1(id INTEGER PRIMARY KEY,workspace BLOB,queue BLOB,target BLOB,journal BLOB)")
                db.execute("INSERT INTO ci_runtime_set_v1 VALUES(1,?,?,?,?)",
                           tuple(bytes([n]) * 16 for n in range(1,5)))
            self.assertEqual(audit.audit_root(snapshot, cognitive_paths={name: snapshot / name for name in paths})
                             ["cognitive"]["witness"], "established")
            with contextlib.closing(sqlite3.connect(snapshot / audit.COGNITIVE_DATABASES[0])) as db, db:
                db.execute("UPDATE ci_workspace_meta SET store=randomblob(16)")
            mismatch = audit.audit_root(snapshot, cognitive_paths={name: snapshot / name for name in paths})
            self.assertIn("witness mismatch", mismatch["cognitive"]["error"])
            with contextlib.closing(sqlite3.connect(snapshot / audit.COGNITIVE_DATABASES[0])) as db, db:
                db.execute("UPDATE ci_workspace_meta SET store=?", (bytes([1]) * 16,))
            with contextlib.closing(sqlite3.connect(snapshot / audit.COGNITIVE_DATABASES[2])) as db, db:
                db.execute("UPDATE ci_change_meta SET token=randomblob(16)")
            bad = audit.audit_root(snapshot, cognitive_paths={name: snapshot / name for name in paths})
            self.assertEqual(bad["cognitive"]["status"], "invalid")
            self.assertIn("binding mismatch", bad["cognitive"]["error"])

    def test_partial_cognitive_set_is_preserved_but_not_reported_bound(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = self._cognitive_set(root)
            paths[audit.COGNITIVE_DATABASES[0]].unlink()
            snapshot = root / "snapshot"
            created = audit.create_snapshot_set(root, snapshot, cognitive_paths=paths)
            self.assertEqual(len(created), 2)
            report = audit.audit_root(snapshot, cognitive_paths={name: snapshot / name for name in paths})
            self.assertEqual(report["cognitive"]["status"], "incomplete")
            self.assertFalse((snapshot / audit.COGNITIVE_DATABASES[0]).exists())

    def test_snapshot_refuses_derived_and_destination_locks(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            root, derived, destination = (parent / name for name in ("native", "derived", "capture"))
            for path in (root, derived, destination):
                path.mkdir()
            with contextlib.closing(sqlite3.connect(root / "r2_memory.db")) as db, db:
                db.execute("CREATE TABLE memories(id INTEGER PRIMARY KEY)")
            paths = self._cognitive_set(derived)
            for blocked in (derived, destination):
                fd = os.open(blocked, os.O_RDONLY | os.O_DIRECTORY)
                try:
                    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    with self.assertRaisesRegex(OSError, "derived or snapshot directory is in use"):
                        audit.create_snapshot_set(root, destination, cognitive_paths=paths)
                    self.assertEqual(list(destination.iterdir()), [])
                finally:
                    os.close(fd)
                # A failed acquisition must release the borrowed-operation
                # native lock and any earlier derived locks.
                for path in (root, derived, destination):
                    probe = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
                    try:
                        fcntl.flock(probe, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    finally:
                        os.close(probe)
            audit.create_snapshot_set(root, destination, cognitive_paths=paths)
            self.assertEqual(audit.verify_snapshot_manifest(destination)["status"], "verified")

    def test_snapshot_absent_derived_parent_cannot_appear_mid_capture(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            root, destination = parent / "native", parent / "capture"
            root.mkdir()
            destination.mkdir()
            absent = parent / "not-created"
            paths = {name: absent / Path(name).name for name in audit.COGNITIVE_DATABASES}
            with audit._exclusive_native_directory(root) as fd:
                with audit._exclusive_snapshot_directories(fd, root, paths, destination) as validate:
                    validate()
                    absent.mkdir()
                    with self.assertRaisesRegex(OSError, "directory identity changed"):
                        validate()
            self.assertEqual(list(destination.iterdir()), [])

    def test_snapshot_refuses_active_native_lock_and_aliases(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = self._cognitive_set(root)
            snapshot = root / "snapshot"
            fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY)
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                with self.assertRaisesRegex(OSError, "directory is in use"):
                    audit.create_snapshot_set(root, snapshot, cognitive_paths=paths)
            finally:
                os.close(fd)
            self.assertEqual(list(snapshot.iterdir()), [])
            os.link(paths[audit.COGNITIVE_DATABASES[0]], root / "r2_memory.db")
            with self.assertRaisesRegex(OSError, "files alias"):
                audit.create_snapshot_set(root, snapshot, cognitive_paths=paths)
            self.assertEqual(list(snapshot.iterdir()), [])

    def test_snapshot_manifest_detects_missing_mixed_and_unexpected_files(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            for name in audit.DATABASES:
                with contextlib.closing(sqlite3.connect(root / name)) as db, db:
                    db.execute("CREATE TABLE example(value INTEGER)")
                    db.execute("INSERT INTO example VALUES(1)")
            paths = self._cognitive_set(root)
            first = root.parent / "first"
            audit.create_snapshot_set(root, first, cognitive_paths=paths)
            self.assertEqual(audit.verify_snapshot_manifest(first)["status"], "verified")
            manifest = first / audit.SNAPSHOT_MANIFEST
            self.assertEqual(stat.S_IMODE(manifest.stat().st_mode), 0o600)
            # Same database identities, but a different captured moment.
            with contextlib.closing(sqlite3.connect(paths[audit.COGNITIVE_DATABASES[0]])) as db, db:
                db.execute("CREATE TABLE later(value TEXT)")
                db.execute("INSERT INTO later VALUES('newer')")
            second = root.parent / "second"
            audit.create_snapshot_set(root, second, cognitive_paths=paths)
            work = first / audit.COGNITIVE_DATABASES[0]
            original = work.read_bytes()
            work.write_bytes((second / audit.COGNITIVE_DATABASES[0]).read_bytes())
            self.assertIn("bytes differ", audit.verify_snapshot_manifest(first)["error"])
            work.write_bytes(original)
            self.assertEqual(audit.verify_snapshot_manifest(first)["status"], "verified")
            unexpected = first / audit.OPTIONAL_DATABASES[0]
            unexpected.parent.mkdir(parents=True)
            unexpected.touch()
            self.assertIn("unexpected snapshot file", audit.verify_snapshot_manifest(first)["error"])
            unexpected.unlink()
            work.unlink()
            self.assertIn("missing", audit.verify_snapshot_manifest(first)["error"])
            os.mkfifo(work, 0o600)
            self.assertIn("invalid snapshot file", audit.verify_snapshot_manifest(first)["error"])
            work.unlink()

    def test_detached_handoffs_distinguish_pending_from_impossible_acknowledgment(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in audit.DATABASES:
                sqlite3.connect(root / name).close()
            paths = self._cognitive_set(root)
            native = root / "r2_memory.db"
            generation, digest, queue_token = bytes([8])*16, bytes([9])*32, bytes([2])*16
            work, queue, index = paths.values()
            with contextlib.closing(sqlite3.connect(native)) as db, db:
                db.executescript("CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB);"
                                 "CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY);"
                                 "INSERT INTO r2_log_events VALUES(9),(10);")
                db.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (generation,))
            with contextlib.closing(sqlite3.connect(index)) as db, db:
                db.execute("INSERT INTO ci_source_revision VALUES(?,2,9,2,1,1,?)", (generation,digest))
                db.execute("INSERT INTO ci_ref VALUES(1,?,2,9)", (generation,))
                db.execute("INSERT INTO ci_episode VALUES(7,1,'conversation_turn')")
                db.execute("INSERT INTO ci_member VALUES(7,1,1)")
                db.execute("INSERT INTO ci_turn_receipt VALUES(?,2,9,1,?,1,7)", (generation,digest))
                db.execute("INSERT INTO ci_turn_scan VALUES(1,?,10,9,0)", (generation,))
                db.execute("INSERT INTO ci_turn_scan_queue VALUES(1,?)", (queue_token,))
                db.execute("INSERT INTO ci_turn_feed VALUES(?,1)", (queue_token,))
                db.execute("INSERT INTO ci_change VALUES(2),(6)")
                db.execute("INSERT INTO ci_turn_scan_gap VALUES(1,9,1)")
                db.execute("INSERT INTO ci_formation_result VALUES(?,2,?,3,9,NULL)", (queue_token,generation))
            with contextlib.closing(sqlite3.connect(queue)) as db, db:
                db.execute("INSERT INTO ci_job VALUES(1,?,2,9,1,?,1,1,2,1,NULL)", (generation,digest))
                db.execute("INSERT INTO ci_formation_offer VALUES(2,?,3,9,1,NULL)", (generation,))
            with contextlib.closing(sqlite3.connect(work)) as db, db:
                db.execute("UPDATE ci_delivery SET done=2,active=6,through_id=7,after_id=4")
            def observe():
                return audit.audit_root(root, cognitive_paths=paths, verify_handoffs=True)["cognitive_handoffs"]
            self.assertEqual(observe()["status"], "checked")
            self.assertEqual(observe()["job_states"], {"2":1})
            self.assertEqual(observe()["checks"]["native_feed"]["examined_through"], 9)
            self.assertEqual(observe()["claim_recovery"], {
                "claimed": 1, "receipt_replayable": 1, "requires_owner_reconciliation": 0,
                "marked_current_attempt": 0, "unmarked_current_attempt": 1})
            with contextlib.closing(sqlite3.connect(index)) as db, db:
                db.execute("INSERT INTO ci_source_revision VALUES(?,2,10,2,1,1,?)", (generation,digest))
            with contextlib.closing(sqlite3.connect(queue)) as db, db:
                db.execute("INSERT INTO ci_job VALUES(2,?,2,10,1,?,1,1,2,1,NULL)", (generation,digest))
                db.execute("CREATE TABLE ci_job_claim_owner(job INTEGER PRIMARY KEY,attempt INTEGER,owner BLOB)")
                db.execute("INSERT INTO ci_job_claim_owner VALUES(2,1,?)", (bytes([5])*16,))
            self.assertEqual(observe()["claim_recovery"], {
                "claimed": 2, "receipt_replayable": 1, "requires_owner_reconciliation": 1,
                "marked_current_attempt": 1, "unmarked_current_attempt": 1})
            with contextlib.closing(sqlite3.connect(queue)) as db, db:
                db.execute("UPDATE ci_job_claim_owner SET attempt=2 WHERE job=2")
            self.assertEqual(observe()["checks"]["claim_owner_record"]["violations"], 1)
            with contextlib.closing(sqlite3.connect(queue)) as db, db:
                db.execute("UPDATE ci_job_claim_owner SET attempt=1 WHERE job=2")
            # A receipt with an unacknowledged claim is valid crash recovery.
            # An acknowledgment for the wrong episode is not.
            with contextlib.closing(sqlite3.connect(queue)) as db, db:
                db.execute("UPDATE ci_job SET state=5,episode=8 WHERE id=1")
            self.assertEqual(observe()["checks"]["acknowledged_turn_receipt"]["violations"], 1)
            with contextlib.closing(sqlite3.connect(queue)) as db, db:
                db.execute("UPDATE ci_job SET episode=7 WHERE id=1")
            with contextlib.closing(sqlite3.connect(index)) as db, db:
                db.execute("UPDATE ci_source_revision SET observation=0 WHERE native_id=9")
                db.execute("DELETE FROM ci_member")
            bad = observe()["checks"]
            self.assertEqual(bad["job_observation"]["violations"], 1)
            self.assertEqual(bad["turn_receipt_anchor"]["violations"], 1)
            with contextlib.closing(sqlite3.connect(index)) as db, db:
                db.execute("UPDATE ci_source_revision SET observation=2 WHERE native_id=9")
                db.execute("INSERT INTO ci_member VALUES(7,1,1)")
                db.execute("DELETE FROM ci_change WHERE id=6")
                db.execute("UPDATE ci_turn_scan SET through_id=11,after_id=5")
                db.execute("UPDATE ci_turn_scan_gap SET repaired_job=99")
                db.execute("UPDATE ci_formation_result SET prior_id=4")
            bad = observe()["checks"]
            self.assertEqual(bad["delivery_checkpoint"]["status"], "invalid")
            self.assertEqual(bad["native_feed"]["status"], "invalid")
            self.assertEqual(bad["queue_bound_gap_repair"]["violations"], 1)
            self.assertEqual(bad["gap_within_examined_range"]["violations"], 1)
            self.assertEqual(bad["formation_result_offer"]["violations"], 1)

    def test_native_cognitive_witness_backup_scope_and_pending_publication(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            expected_tables = ("r2_reality_self", "r2_fridge_items", "memories",
                               "reward_events", "addiction_events")
            for name, table in zip(audit.DATABASES, expected_tables):
                with contextlib.closing(sqlite3.connect(root / name)) as db, db:
                    db.execute(f"CREATE TABLE {table}(id INTEGER PRIMARY KEY)")
            paths = self._cognitive_set(root)
            expected = b"R2CISET1" + b"".join(bytes([n])*16 for n in range(1,5))
            marker, pending = root / audit.NATIVE_COGNITIVE_MARKER, root / audit.NATIVE_COGNITIVE_PENDING
            pending.write_bytes(expected)
            snapshot = root.parent / "snapshot"
            disabled = audit.audit_root(root)
            self.assertEqual(disabled["native_cognitive_witness"]["status"], "pending")
            self.assertIsNone(disabled["native_cognitive_witness"]["error"])
            self.assertIsNotNone(disabled["native_cognitive_witness"]["warning"])
            with self.assertRaisesRegex(OSError, "requires all three"):
                audit.create_snapshot_set(root, snapshot)
            self.assertEqual(list(snapshot.iterdir()), [])
            configured = audit.audit_root(root, cognitive_paths=paths)
            self.assertIsNone(configured["native_cognitive_witness"]["error"])
            os.link(pending, marker)
            self.assertEqual(audit._native_cognitive_witness(root)["status"], "linked_pending")
            audit.create_snapshot_set(root, snapshot, cognitive_paths=paths)
            self.assertEqual(marker.read_bytes(), expected)
            self.assertEqual(pending.read_bytes(), expected)
            self.assertEqual((snapshot / audit.NATIVE_COGNITIVE_MARKER).read_bytes(), expected)
            self.assertFalse((snapshot / audit.NATIVE_COGNITIVE_PENDING).exists())
            manifest = audit.verify_snapshot_manifest(snapshot)
            self.assertEqual(manifest["format"], 3)
            self.assertIn(audit.NATIVE_COGNITIVE_MARKER, manifest["present"])
            restored = root.parent / "restored"
            self.assertEqual(audit.restore_snapshot_set(snapshot, restored)["status"], "restored")
            self.assertEqual(audit.verify_snapshot_manifest(restored), manifest)
            pending.unlink()
            for path in paths.values():
                path.unlink()
            absent = audit.audit_root(root, cognitive_paths=paths)
            self.assertIn("no complete configured set", absent["native_cognitive_witness"]["error"])
            marker.unlink()
            pending.write_bytes(b"partial")
            with self.assertRaisesRegex(OSError, "partial"):
                audit.create_snapshot_set(root, root.parent / "invalid", cognitive_paths=paths)
            self.assertEqual(pending.read_bytes(), b"partial")

    def test_retained_witness_restore_requires_native_owner_tables(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            root = parent / "source"
            root.mkdir()
            tables = ("r2_reality_self", "r2_fridge_items", "memories",
                      "reward_events", "addiction_events")
            for name, table in zip(audit.DATABASES, tables):
                with contextlib.closing(sqlite3.connect(root / name)) as db, db:
                    db.execute(f"CREATE TABLE {table}(id INTEGER PRIMARY KEY)")
            paths = self._cognitive_set(root)
            witness = b"R2CISET1" + b"".join(bytes([n])*16 for n in range(1,5))
            (root / audit.NATIVE_COGNITIVE_MARKER).write_bytes(witness)
            # A complete original set may have lost its initialized marker;
            # reservation of that complete set is not permission to recreate it.
            (root / audit.PROVISION_MARKERS[2]).touch()
            sealed = parent / "reserved"
            audit.create_snapshot_set(root, sealed, cognitive_paths=paths)
            before = audit.verify_snapshot_manifest(sealed)
            self.assertEqual(before["status"], "verified")
            with self.assertRaisesRegex(ValueError, "logical audit failed"):
                audit.restore_snapshot_set(sealed, parent / "denied")
            restored = audit.restore_snapshot_set(
                sealed, parent / "restored", allow_native_provision=True)
            self.assertEqual(restored["native_provision"]["status"], "reserved")
            self.assertEqual(audit.verify_snapshot_manifest(sealed), before)
            self.assertEqual(audit.verify_snapshot_manifest(parent / "restored"), before)
            (root / audit.PROVISION_MARKERS[2]).unlink()
            # A healthy SQLite container and a matching derived identity do
            # not establish that the original native owner schema survived.
            with contextlib.closing(sqlite3.connect(root / "r2_rewards.db")) as db, db:
                db.execute("ALTER TABLE reward_events RENAME TO unrelated_events")
            wrong = parent / "wrong-owner"
            audit.create_snapshot_set(root, wrong, cognitive_paths=paths)
            self.assertEqual(audit.verify_snapshot_manifest(wrong)["status"], "verified")
            for explicit in (False, True):
                destination = parent / f"wrong-restore-{explicit}"
                with self.assertRaisesRegex(ValueError, "r2_rewards.db/reward_events"):
                    audit.restore_snapshot_set(wrong, destination, allow_native_provision=explicit)
                self.assertFalse(destination.exists())
            self.assertEqual(list(parent.glob(".r2-restore-*")), [])
            with patch("sys.argv", [str(SCRIPT), "--root", str(wrong),
                                    "--verify-snapshot", "--json"]), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(audit.main(), 2)

    def test_restore_does_not_adopt_unmarked_empty_native_roles(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            root = parent / "source"
            root.mkdir()
            for name in audit.DATABASES:
                (root / name).touch()
            sealed = parent / "sealed"
            audit.create_snapshot_set(root, sealed)
            self.assertEqual(audit.verify_snapshot_manifest(sealed)["status"], "verified")
            for explicit in (False, True):
                destination = parent / f"restore-{explicit}"
                with self.assertRaisesRegex(ValueError, "logical audit failed"):
                    audit.restore_snapshot_set(sealed, destination, allow_native_provision=explicit)
                self.assertFalse(destination.exists())
            self.assertTrue(all((root / name).stat().st_size == 0 for name in audit.DATABASES))
            self.assertTrue(all((sealed / name).stat().st_size == 0 for name in audit.DATABASES))

    def test_old_manifest_format_remains_readable_without_new_marker(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            sqlite3.connect(root / "r2_memory.db").close()
            snapshot = root / "snapshot"
            audit.create_snapshot_set(root, snapshot)
            path = snapshot / audit.SNAPSHOT_MANIFEST
            data = json.loads(path.read_text())
            data["format"] = 1
            del data["entries"][audit.NATIVE_COGNITIVE_MARKER]
            for name in audit.PROVISION_MARKERS:
                del data["entries"][name]
            path.write_text(json.dumps(data))
            self.assertEqual(audit.verify_snapshot_manifest(snapshot)["format"], 1)
            (snapshot / audit.NATIVE_COGNITIVE_MARKER).write_bytes(b"unrecorded")
            self.assertIn("unrecorded", audit.verify_snapshot_manifest(snapshot)["error"])

    def test_detached_restore_preserves_exact_set_and_never_replaces(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            expected = ("r2_reality_self", "r2_fridge_items", "memories", "reward_events", "addiction_events")
            for name, table in zip(audit.DATABASES, expected):
                with contextlib.closing(sqlite3.connect(root / name)) as db, db:
                    db.execute(f"CREATE TABLE {table}(id INTEGER PRIMARY KEY,value TEXT)")
                    db.executemany(f"INSERT INTO {table} VALUES(?,?)", [(7,"same"),(19,"same")])
            (root / audit.INITIALIZED_MARKER).touch()
            paths = self._cognitive_set(root)
            sealed, restored = root.parent / "sealed", root.parent / "restored"
            audit.create_snapshot_set(root, sealed, cognitive_paths=paths)
            before = audit.verify_snapshot_manifest(sealed)
            fd = os.open(sealed / "Cognitive", os.O_RDONLY | os.O_DIRECTORY)
            try:
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                with self.assertRaisesRegex(OSError, "derived or snapshot directory is in use"):
                    audit.restore_snapshot_set(sealed, restored)
                self.assertFalse(restored.exists())
                self.assertEqual(list(root.parent.glob(".r2-restore-*")), [])
            finally:
                os.close(fd)
            result = audit.restore_snapshot_set(sealed, restored)
            self.assertEqual(result["status"], "restored")
            self.assertFalse(result["activated"])
            self.assertEqual(audit.verify_snapshot_manifest(restored), before)
            self.assertEqual(audit.verify_snapshot_manifest(sealed), before)
            with contextlib.closing(sqlite3.connect(restored / "r2_memory.db")) as db:
                self.assertEqual(db.execute("SELECT id,value FROM memories ORDER BY id").fetchall(),
                                 [(7,"same"),(19,"same")])
            with self.assertRaises(FileExistsError):
                audit.restore_snapshot_set(sealed, restored)
            empty = root.parent / "empty"
            empty.mkdir()
            with self.assertRaises(FileExistsError):
                audit.restore_snapshot_set(sealed, empty)
            self.assertEqual(list(empty.iterdir()), [])
            failed = root.parent / "failed"
            with patch.object(audit, "_rename_new_directory", side_effect=OSError("injected publication failure")):
                with self.assertRaisesRegex(OSError, "publication failure"):
                    audit.restore_snapshot_set(sealed, failed)
            self.assertFalse(failed.exists())
            self.assertEqual(list(root.parent.glob(".r2-restore-*")), [])
            self.assertEqual(audit.verify_snapshot_manifest(sealed), before)

    def test_detached_restore_rejects_incomplete_and_modified_sets(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            with contextlib.closing(sqlite3.connect(root / "r2_memory.db")) as db, db:
                db.execute("CREATE TABLE r2_fridge_items(name TEXT, qty INTEGER)")
                db.execute("INSERT INTO r2_fridge_items VALUES('old',3)")
            sealed = root.parent / "sealed"
            audit.create_snapshot_set(root, sealed)
            restored = root.parent / "restored"
            with self.assertRaisesRegex(ValueError, "logical audit failed"):
                audit.restore_snapshot_set(sealed, restored)
            self.assertFalse(restored.exists())
            result = audit.restore_snapshot_set(sealed, restored, legacy_memory_only=True)
            self.assertEqual(result["status"], "restored")
            self.assertFalse((restored / "r2_fridge.db").exists())
            with contextlib.closing(sqlite3.connect(sealed / "r2_memory.db")) as db, db:
                db.execute("UPDATE r2_fridge_items SET qty=9")
            with self.assertRaisesRegex(ValueError, "manifest is not verified"):
                audit.restore_snapshot_set(sealed, root.parent / "invalid", legacy_memory_only=True)
            self.assertFalse((root.parent / "invalid").exists())

    def test_snapshot_space_failure_precedes_copy_and_manifest(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with contextlib.closing(sqlite3.connect(root / "r2_memory.db")) as db, db:
                db.execute("CREATE TABLE memories(id INTEGER)")
            snapshot = root / "snapshot"
            original = (root / "r2_memory.db").read_bytes()
            with patch.object(audit.shutil, "disk_usage", return_value=type("Space", (), {"free": 0})()):
                with self.assertRaisesRegex(OSError, "insufficient snapshot space"):
                    audit.create_snapshot_set(root, snapshot)
            self.assertEqual(list(snapshot.iterdir()), [])
            self.assertEqual((root / "r2_memory.db").read_bytes(), original)
            audit.create_snapshot_set(root, snapshot)
            (snapshot / audit.SNAPSHOT_PENDING).write_text("interrupted", encoding="utf-8")
            self.assertIn("interrupted", audit.verify_snapshot_manifest(snapshot)["error"])

    def test_snapshot_covers_all_five_persistent_database_files(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            snapshots = Path(directory) / "snapshots"
            root.mkdir()
            for name in audit.DATABASES:
                sqlite3.connect(root / name).close()

            created = audit.create_snapshot_set(root, snapshots)

            self.assertEqual({path.name for path in created}, set(audit.DATABASES))
            self.assertEqual(len(created), 5)
            report = audit.audit_root(snapshots)
            self.assertEqual(report["summary"]["missing"], [])

    def test_optional_gameboy_databases_are_audited_and_snapshotted(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            snapshots = Path(directory) / "snapshots"
            device_state = root / "Devices" / "GameBoyAdvance" / "State"
            device_state.mkdir(parents=True)
            device_root = device_state.parent
            sqlite3.connect(device_root / "gameboy.db").close()
            sqlite3.connect(device_state / "console_state.db").close()

            report = audit.audit_root(root)
            self.assertEqual(report["summary"]["optional_found"], 2)
            self.assertEqual(report["summary"]["optional_missing"], [])
            for name in audit.OPTIONAL_DATABASES:
                self.assertEqual(report["databases"][name]["integrity"], ["ok"])

            created = audit.create_snapshot_set(root, snapshots)
            self.assertEqual(
                {str(path.relative_to(snapshots)) for path in created},
                set(audit.OPTIONAL_DATABASES),
            )
            snapshot_report = audit.audit_root(snapshots)
            self.assertEqual(snapshot_report["summary"]["optional_found"], 2)
            self.assertEqual(snapshot_report["summary"]["integrity_failures"], [])

    def test_cli_audits_installed_gameboy_stores_beside_core_and_reopens_snapshot(self):
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory)
            root = home / "R2"
            root.mkdir()
            for name in audit.DATABASES:
                sqlite3.connect(root / name).close()
            device = home / "Devices" / "GameBoyAdvance"
            (device / "State").mkdir(parents=True)
            originals = {}
            for relative in ("gameboy.db", "State/console_state.db"):
                path = device / relative
                with contextlib.closing(sqlite3.connect(path)) as db:
                    db.execute("CREATE TABLE history(record TEXT)")
                    db.execute("INSERT INTO history VALUES(?)", (relative,))
                    db.commit()
                originals[relative] = path.read_bytes()

            snapshots = home / "snapshots"
            args = [str(SCRIPT), "--root", str(root), "--gameboy-root", str(device), "--json"]
            output = io.StringIO()
            with patch("sys.argv", [*args, "--snapshot-dir", str(snapshots)]), contextlib.redirect_stdout(output):
                self.assertEqual(audit.main(), 0)
            report = json.loads(output.getvalue())
            self.assertEqual(report["summary"]["optional_found"], 2)
            for relative, original in originals.items():
                name = f"Devices/GameBoyAdvance/{relative}"
                snapshot = snapshots / name
                self.assertEqual(report["databases"][name]["path"], str(snapshot))
                self.assertEqual((device / relative).read_bytes(), original)
                with contextlib.closing(sqlite3.connect(snapshot)) as copy:
                    self.assertEqual(copy.execute("SELECT record FROM history").fetchall(), [(relative,)])

            (device / "State" / "console_state.db").write_bytes(b"corrupt fixture")
            output = io.StringIO()
            with patch("sys.argv", args), contextlib.redirect_stdout(output):
                self.assertEqual(audit.main(), 2)
            self.assertIn("Devices/GameBoyAdvance/State/console_state.db",
                          json.loads(output.getvalue())["summary"]["integrity_failures"])

    def test_explicit_memory_only_snapshot_keeps_modern_missing_database_checks(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            memory = root / "r2_memory.db"
            with sqlite3.connect(memory) as db:
                db.executescript(
                    "CREATE TABLE r2_fridge_items(name TEXT PRIMARY KEY, qty INTEGER);"
                    "INSERT INTO r2_fridge_items VALUES('legacy pear',2);"
                )
            first = Path(directory) / "legacy-snapshot"
            with patch("sys.argv", ["audit_r2_databases.py", "--root", str(root),
                            "--snapshot-dir", str(first), "--legacy-memory-only"]), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(audit.main(), 0)
            self.assertEqual({p.name for p in first.iterdir()}, {"r2_memory.db", audit.SNAPSHOT_MANIFEST})
            self.assertFalse((root / "r2_fridge.db").exists())

            sqlite3.connect(root / "r2_fridge.db").close()
            second = Path(directory) / "partial-snapshot"
            with patch("sys.argv", ["audit_r2_databases.py", "--root", str(root),
                            "--snapshot-dir", str(second), "--legacy-memory-only"]), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(audit.main(), 2)

    def test_cli_fails_preflight_when_expected_databases_are_missing(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            sqlite3.connect(root / "r2_reality.db").close()
            output = io.StringIO()
            with patch("sys.argv", [str(SCRIPT), "--root", str(root)]), \
                 contextlib.redirect_stdout(output):
                self.assertEqual(audit.main(), 2)
            self.assertIn("MISSING  r2_fridge.db", output.getvalue())
            self.assertIn("MISSING  r2_memory.db", output.getvalue())
            self.assertIn("MISSING  r2_rewards.db", output.getvalue())
            self.assertIn("MISSING  r2_addictions.db", output.getvalue())

    def test_relationship_reopen_failure_is_not_reported_as_legacy_skip(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in audit.DATABASES:
                sqlite3.connect(root / name).close()
            original = audit._readonly_connection
            opens = {}

            def fail_second_memory_open(path):
                opens[path.name] = opens.get(path.name, 0) + 1
                if path.name == "r2_memory.db" and opens[path.name] == 2:
                    raise sqlite3.OperationalError("injected relationship reopen failure")
                return original(path)

            output = io.StringIO()
            with patch.object(audit, "_readonly_connection", side_effect=fail_second_memory_open), \
                 patch("sys.argv", [str(SCRIPT), "--root", str(root), "--json"]), \
                 contextlib.redirect_stdout(output):
                self.assertEqual(audit.main(), 2)
            report = json.loads(output.getvalue())
            self.assertEqual(report["summary"]["integrity_failures"], [])
            failures = report["summary"]["relationship_failures"]
            self.assertTrue(failures)
            self.assertTrue(all(item["status"] == "error" for item in failures))
            self.assertTrue(all("injected relationship reopen failure" in item["reason"]
                                for item in failures))
            self.assertTrue(any(item["source_database"] == "r2_rewards.db"
                                and item["target_database"] == "r2_memory.db"
                                for item in failures))

    def test_relationship_target_stays_at_the_selected_snapshot(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            memory = root / "r2_memory.db"
            with contextlib.closing(sqlite3.connect(memory)) as writer:
                writer.executescript(
                    "PRAGMA journal_mode=WAL;"
                    "CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY);"
                    "INSERT INTO r2_log_events VALUES(1),(2);"
                )
                with contextlib.closing(sqlite3.connect(root / "r2_rewards.db")) as rewards:
                    rewards.executescript(
                        "CREATE TABLE reward_events(log_event_id INTEGER);"
                        "INSERT INTO reward_events VALUES(1),(2);"
                    )
                original = audit._relationship_check

                def change_live_target(*args):
                    if args[2] == "reward_events":
                        with writer:
                            writer.execute("DELETE FROM r2_log_events WHERE id=2")
                    return original(*args)

                with patch.object(audit, "_relationship_check", side_effect=change_live_target):
                    report = audit.audit_root(root)
                link = next(item for item in report["relationships"]
                            if item["source_table"] == "reward_events")
                self.assertEqual(link["status"], "checked")
                self.assertEqual(link["checked_rows"], 2)
                self.assertEqual(link["orphan_count"], 0)
                later = audit.audit_root(root)["summary"]["relationship_failures"]
                self.assertEqual(len(later), 1)
                self.assertEqual(later[0]["orphan_values"], [2])

    def test_relationship_blob_id_preserves_json_diagnostic(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in audit.DATABASES:
                sqlite3.connect(root / name).close()
            with contextlib.closing(sqlite3.connect(root / "r2_memory.db")) as db:
                db.executescript(
                    "CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY);"
                    "INSERT INTO r2_log_events VALUES(1);"
                    "CREATE TABLE r2_log_conversations(event_id INTEGER);"
                    "INSERT INTO r2_log_conversations VALUES(1),(X'00FF');"
                )
            output = io.StringIO()
            with patch("sys.argv", [str(SCRIPT), "--root", str(root), "--json"]), \
                 contextlib.redirect_stdout(output):
                self.assertEqual(audit.main(), 2)
            failures = json.loads(output.getvalue())["summary"]["relationship_failures"]
            self.assertEqual(len(failures), 1)
            self.assertEqual(failures[0]["checked_rows"], 2)
            self.assertEqual(failures[0]["orphan_count"], 1)
            self.assertEqual(failures[0]["orphan_values"], [{"type": "blob", "hex": "00ff"}])

    def test_memory_only_snapshot_refuses_nonregular_paths_and_orphaned_sidecars(self):
        for obstruction in ("directory", "fifo", "orphaned wal"):
            with self.subTest(obstruction=obstruction), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                with sqlite3.connect(root / "r2_memory.db") as db:
                    db.execute("CREATE TABLE r2_fridge_items (name TEXT, quantity INTEGER)")
                fridge = root / "r2_fridge.db"
                if obstruction == "directory":
                    fridge.mkdir()
                elif obstruction == "fifo":
                    os.mkfifo(fridge)
                else:
                    fridge = root / "r2_fridge.db-wal"
                    fridge.write_bytes(b"preserve recovery evidence")

                snapshot = root / "snapshot"
                args = [str(SCRIPT), "--root", str(root), "--snapshot-dir",
                        str(snapshot), "--legacy-memory-only", "--json"]
                output = io.StringIO()
                with patch("sys.argv", args), contextlib.redirect_stdout(output):
                    self.assertEqual(audit.main(), 2)
                report = audit.audit_root(root)
                self.assertIn("r2_fridge.db", report["summary"]["integrity_failures"])
                self.assertNotIn("r2_fridge.db", report["summary"]["missing"])
                self.assertEqual(list(snapshot.iterdir()), [])
                self.assertTrue(fridge.exists())
                if obstruction == "orphaned wal":
                    self.assertEqual(fridge.read_bytes(), b"preserve recovery evidence")


    def test_native_provision_snapshot_and_restore_preserve_zero_reservations(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            root = parent / "source"
            root.mkdir()
            fresh, _, reserved = audit.PROVISION_MARKERS
            (root / fresh).touch()
            (root / "r2_memory.db").touch()
            snapshot = parent / "snapshot"
            audit.create_snapshot_set(root, snapshot)
            self.assertEqual((snapshot / "r2_memory.db").stat().st_size, 0)
            self.assertEqual(audit.verify_snapshot_manifest(snapshot)["format"], 3)
            self.assertEqual(audit.audit_root(snapshot)["native_provision"]["status"], "reserving")
            with self.assertRaises(ValueError):
                audit.restore_snapshot_set(snapshot, parent / "denied")
            result = audit.restore_snapshot_set(snapshot, parent / "restored", allow_native_provision=True)
            self.assertEqual(result["native_provision"]["status"], "reserving")
            self.assertEqual((parent / "restored" / "r2_memory.db").stat().st_size, 0)
            (root / reserved).touch()
            with self.assertRaises(OSError):
                audit.create_snapshot_set(root, parent / "broken")
            self.assertFalse((parent / "broken" / audit.SNAPSHOT_MANIFEST).exists())

    def test_retained_cognitive_witness_cannot_authorize_native_recreation(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            marker = root / audit.NATIVE_COGNITIVE_PENDING
            marker.write_bytes(b"partial")
            def check(*args):
                output = io.StringIO()
                with patch("sys.argv", [str(SCRIPT), "--root", str(root), "--json",
                                        *args]), contextlib.redirect_stdout(output):
                    self.assertEqual(audit.main(), 2)
                return json.loads(output.getvalue())
            report = check("--allow-native-provision")
            self.assertIn("existing cognitive installation", report["summary"]["native_provision_error"])
            self.assertFalse((root / "r2_memory.db").exists())
            with contextlib.closing(sqlite3.connect(root / "r2_memory.db")) as db, db:
                db.execute("CREATE TABLE r2_fridge_items(name TEXT,qty INTEGER)")
            report = check("--allow-native-provision")
            self.assertIn("existing cognitive installation", report["summary"]["native_provision_error"])
            self.assertFalse(audit._recognized_legacy_memory(report))
            self.assertEqual(marker.read_bytes(), b"partial")
            self.assertFalse((root / "r2_fridge.db").exists())

    def test_explicit_fresh_install_is_not_an_unmarked_partial_install(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            root.mkdir()
            snapshot = Path(directory) / "snapshot"
            with patch("sys.argv", [str(SCRIPT), "--root", str(root), "--snapshot-dir",
                                    str(snapshot), "--allow-native-provision", "--json"]), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(audit.main(), 0)
            self.assertEqual(audit.verify_snapshot_manifest(snapshot)["present"], [])
            self.assertEqual(list(root.iterdir()), [])
            for name in audit.DATABASES:
                (root / name).touch()
            empty_roles = Path(directory) / "empty-roles"
            with patch("sys.argv", [str(SCRIPT), "--root", str(root), "--snapshot-dir",
                                    str(empty_roles), "--allow-native-provision", "--json"]), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(audit.main(), 2)
            self.assertTrue(all((empty_roles / name).stat().st_size == 0 for name in audit.DATABASES))
            for name in audit.DATABASES:
                (root / name).unlink()
            (root / "r2_fridge.db").touch()
            with patch("sys.argv", [str(SCRIPT), "--root", str(root),
                                    "--allow-native-provision", "--json"]), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(audit.main(), 2)


if __name__ == "__main__":
    unittest.main()
