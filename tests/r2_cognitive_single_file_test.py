#!/usr/bin/env python3
"""Synthetic row/schema fixtures for detached CI-22 assembly.

These intentionally small parent schemas are NOT the production catalog.
A full prepared snapshot and complete runtime remain separate gates.
"""
from contextlib import ExitStack, closing
import sqlite3
import unittest

from r2_cognitive_single_file import (
    APPLICATION_ID, META_TABLE, SEAL_TABLE, ROLE_IDS, STAGE_TABLES,
    STAGE_TRIGGERS, ROLE_LOCAL_TRIGGERS, ROLES, build, physical_catalog_digest, role_identity,
)


def fixture(role):
    db = sqlite3.connect(":memory:")
    db.execute(f"PRAGMA application_id={ROLE_IDS[role]}")
    db.execute("PRAGMA user_version=1")
    db.execute("PRAGMA foreign_keys=ON")
    w, q, t, j = (bytes([n])*16 for n in range(1,5))
    if role == "workspace":
        db.executescript("CREATE TABLE ci_workspace_meta(id INTEGER PRIMARY KEY,store BLOB);"
                         "CREATE TABLE ci_delivery(id INTEGER PRIMARY KEY,target BLOB,journal BLOB);")
        db.execute("INSERT INTO ci_workspace_meta VALUES(1,?)", (w,))
        db.execute("INSERT INTO ci_delivery VALUES(1,?,?)", (t,j))
    elif role == "queue":
        db.execute("CREATE TABLE ci_queue_meta(id INTEGER PRIMARY KEY,token BLOB,target BLOB)")
        db.execute("INSERT INTO ci_queue_meta VALUES(1,?,?)", (q,t))
    else:
        db.executescript("CREATE TABLE ci_consolidation_meta(id INTEGER PRIMARY KEY,token BLOB);"
                         "CREATE TABLE ci_change_meta(id INTEGER PRIMARY KEY,token BLOB);"
                         "CREATE TABLE ci_runtime_set_v1(id INTEGER PRIMARY KEY,workspace BLOB,queue BLOB,target BLOB,journal BLOB);")
        db.execute("INSERT INTO ci_consolidation_meta VALUES(1,?)", (t,))
        db.execute("INSERT INTO ci_change_meta VALUES(1,?)", (j,))
        db.execute("INSERT INTO ci_runtime_set_v1 VALUES(1,?,?,?,?)", (w,q,t,j))
    if role != "queue":
        m, f, v, e = STAGE_TABLES
        db.executescript(f"CREATE TABLE {m}(id BLOB PRIMARY KEY,header BLOB) WITHOUT ROWID;"
                         f"CREATE TABLE {f}(manifest BLOB REFERENCES {m}(id),position INTEGER,kind INTEGER,"
                         "PRIMARY KEY(manifest,position)) WITHOUT ROWID;"
                         f"CREATE TABLE {v}(manifest BLOB PRIMARY KEY REFERENCES {m}(id)) WITHOUT ROWID;"
                         f"CREATE TABLE {e}(manifest BLOB PRIMARY KEY,serial INTEGER) WITHOUT ROWID;")
        for name in sorted(STAGE_TRIGGERS):
            owner = f if "frame" in name else m
            db.execute(f"CREATE TRIGGER {name} AFTER UPDATE ON {owner} BEGIN SELECT 1; END")
        db.execute(f"INSERT INTO {m} VALUES(?,?)", (b"x"*32,role.encode()))
        db.execute(f"INSERT INTO {f} VALUES(?,1,?)", (b"x"*32,1 if role=="workspace" else 2))
        db.executescript(
            "CREATE TABLE ci_cumulative_manifest(id INTEGER PRIMARY KEY AUTOINCREMENT,payload TEXT);"
            "CREATE TABLE ci_cumulative_manifest_source(manifest INTEGER REFERENCES ci_cumulative_manifest(id));"
            "CREATE TABLE ci_cumulative_manifest_page(manifest INTEGER REFERENCES ci_cumulative_manifest(id));"
            "CREATE TABLE ci_cumulative_manifest_identity(id INTEGER PRIMARY KEY,payload TEXT);"
            "CREATE TABLE ci_extended_audit_epoch(scope INTEGER PRIMARY KEY,serial INTEGER);"
            "CREATE TRIGGER ci_cumulative_manifest_identity_capture AFTER INSERT ON ci_cumulative_manifest "
            "BEGIN INSERT INTO ci_cumulative_manifest_identity VALUES(new.id,new.payload); END;"
            "CREATE TRIGGER ci_cumulative_manifest_identity_update BEFORE UPDATE ON ci_cumulative_manifest_identity "
            "BEGIN SELECT RAISE(ABORT,'immutable'); END;"
            "CREATE TRIGGER ci_cumulative_manifest_identity_delete BEFORE DELETE ON ci_cumulative_manifest_identity "
            "BEGIN SELECT RAISE(ABORT,'immutable'); END;"
            f"CREATE TRIGGER {role}_audit AFTER UPDATE ON ci_cumulative_manifest "
            "BEGIN UPDATE ci_extended_audit_epoch SET serial=serial+1 WHERE scope=new.id; END;"
        )
        db.execute("INSERT INTO ci_cumulative_manifest VALUES(9,?)", (role,))
        db.execute("INSERT INTO ci_cumulative_manifest_source VALUES(9)")
        db.execute("INSERT INTO ci_cumulative_manifest_page VALUES(9)")
        db.execute("INSERT INTO ci_extended_audit_epoch VALUES(9,?)", (1 if role == "workspace" else 2,))
        name = "decision" if role == "workspace" else "result"
        db.execute(f"CREATE TABLE {name}(manifest BLOB REFERENCES {m}(id))")
        db.execute(f"INSERT INTO {name} VALUES(?)", (b"x"*32,))
        db.execute(f"CREATE VIEW {name}_view AS SELECT header FROM {m}")
    db.executescript(f"CREATE TABLE {role}_rows(payload TEXT,rowid TEXT,derived TEXT GENERATED ALWAYS AS (payload||'!') STORED);"
                     f"INSERT INTO {role}_rows(_rowid_,payload,rowid) VALUES(99,'a','shadow'),(123,'b','shadow');"
                     f"CREATE TABLE {role}_sequence(id INTEGER PRIMARY KEY AUTOINCREMENT,data BLOB);"
                     f"INSERT INTO {role}_sequence(id,data) VALUES(100,X'01');"
                     f"DELETE FROM {role}_sequence;"
                     f"CREATE TABLE {role}_events(n INTEGER);"
                     f"CREATE TRIGGER {role}_event AFTER INSERT ON {role}_rows BEGIN INSERT INTO {role}_events VALUES(1); END;")
    db.commit()
    return db


class SingleFileAssemblyTest(unittest.TestCase):
    def open_stores(self, stack):
        return {role: stack.enter_context(closing(fixture(role))) for role in ROLES}

    def test_complete_copy_keeps_role_lineage_rows_triggers_and_sequences(self):
        with ExitStack() as stack:
            stores = self.open_stores(stack)
            dest = stack.enter_context(closing(sqlite3.connect(":memory:")))
            original = {role: tuple(db.iterdump()) for role,db in stores.items()}
            report = build(stores,dest,b"s"*32)
            self.assertFalse(report["production_equivalence_proven"])
            self.assertEqual(report["application_id"], APPLICATION_ID)
            self.assertEqual(report["physical_catalog_sha256"], physical_catalog_digest(dest).hex())
            self.assertEqual(dest.execute(f"SELECT manifest,catalog FROM {SEAL_TABLE}").fetchone(),
                             (b"s"*32,bytes.fromhex(report["physical_catalog_sha256"])))
            self.assertEqual(dest.execute(f"SELECT count(*) FROM {META_TABLE}").fetchone()[0],3)
            self.assertEqual(role_identity(dest,dest,dest), role_identity(*(stores[r] for r in ROLES)))
            self.assertEqual(dest.execute("SELECT header FROM decision_view").fetchone(), (b"workspace",))
            self.assertEqual(dest.execute("SELECT header FROM result_view").fetchone(), (b"index",))
            self.assertEqual(dest.execute("SELECT kind FROM r2w_ci_extended_frame_v1").fetchone(), (1,))
            self.assertEqual(dest.execute("SELECT kind FROM r2i_ci_extended_frame_v1").fetchone(), (2,))
            self.assertEqual(dest.execute("SELECT count(*) FROM sqlite_schema WHERE name LIKE 'r2w_%' AND type='trigger'").fetchone()[0],
                             len(ROLE_LOCAL_TRIGGERS))
            dest.execute("INSERT INTO r2w_ci_cumulative_manifest(payload) VALUES('workspace next')")
            self.assertEqual(dest.execute("SELECT id,payload FROM r2w_ci_cumulative_manifest_identity ORDER BY id").fetchall(),
                             [(9, "workspace"), (10, "workspace next")])
            self.assertEqual(dest.execute("SELECT id,payload FROM r2i_ci_cumulative_manifest_identity").fetchall(),
                             [(9, "index")])
            with self.assertRaises(sqlite3.IntegrityError):
                dest.execute("INSERT INTO r2i_ci_cumulative_manifest_page VALUES(10)")
            dest.execute("UPDATE r2w_ci_cumulative_manifest SET payload='changed' WHERE id=9")
            self.assertEqual(dest.execute("SELECT serial FROM r2w_ci_extended_audit_epoch").fetchone(), (2,))
            self.assertEqual(dest.execute("SELECT serial FROM r2i_ci_extended_audit_epoch").fetchone(), (2,))
            for role in ROLES:
                self.assertEqual(tuple(stores[role].iterdump()), original[role])
                self.assertEqual(dest.execute(f"SELECT _rowid_,payload,rowid,derived FROM {role}_rows ORDER BY _rowid_").fetchall(),
                                 [(99,"a","shadow","a!"),(123,"b","shadow","b!")])
                self.assertEqual(dest.execute(f"SELECT count(*) FROM {role}_events").fetchone(), (0,))
                dest.execute(f"INSERT INTO {role}_sequence(data) VALUES(X'02')")
                self.assertEqual(dest.execute(f"SELECT id FROM {role}_sequence").fetchone(), (101,))
                dest.execute(f"INSERT INTO {role}_rows(payload,rowid) VALUES('c','shadow')")
                self.assertEqual(dest.execute(f"SELECT count(*) FROM {role}_events").fetchone(), (1,))
            self.assertEqual(dest.execute("PRAGMA foreign_key_check").fetchall(),[])
            self.assertEqual(dest.execute("PRAGMA foreign_keys").fetchone(),(1,))

    def test_unknown_collision_leaves_blank_destination(self):
        with ExitStack() as stack:
            stores = self.open_stores(stack)
            dest = stack.enter_context(closing(sqlite3.connect(":memory:")))
            stores["workspace"].execute("CREATE TABLE unexpected(id INTEGER)")
            stores["index"].execute("CREATE TABLE UNEXPECTED(id INTEGER)")
            with self.assertRaisesRegex(ValueError,"unresolved object collision"):
                build(stores,dest,b"s"*32)
            self.assertEqual(dest.execute("SELECT count(*) FROM sqlite_schema").fetchone(),(0,))
            self.assertEqual(dest.execute("PRAGMA application_id").fetchone(),(0,))

    def test_wrong_lineage_refused_before_any_write(self):
        with ExitStack() as stack:
            stores = self.open_stores(stack)
            dest = stack.enter_context(closing(sqlite3.connect(":memory:")))
            stores["queue"].execute("UPDATE ci_queue_meta SET target=?", (b"z"*16,))
            stores["queue"].commit()
            with self.assertRaisesRegex(ValueError,"lineage"):
                build(stores,dest,b"s"*32)
            self.assertEqual(dest.execute("SELECT count(*) FROM sqlite_schema").fetchone(),(0,))

    def test_missing_local_parent_cannot_be_supplied_by_another_role(self):
        with ExitStack() as stack:
            stores = self.open_stores(stack)
            dest = stack.enter_context(closing(sqlite3.connect(":memory:")))
            stores["queue"].execute("CREATE TABLE bad(parent INTEGER REFERENCES only_index(id))")
            stores["index"].execute("CREATE TABLE only_index(id INTEGER PRIMARY KEY)")
            with self.assertRaisesRegex(ValueError,"foreign key parent absent"):
                build(stores,dest,b"s"*32)
            self.assertEqual(dest.execute("SELECT count(*) FROM sqlite_schema").fetchone(),(0,))


if __name__ == "__main__":
    unittest.main()
