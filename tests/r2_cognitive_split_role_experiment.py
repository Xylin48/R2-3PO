"""External placement witness for enrolled, detached split-index roles."""
from contextlib import contextmanager
from dataclasses import dataclass
import hashlib

from r2_cognitive_projection_experiment import TABLES, one, token
from r2_cognitive_single_file import physical_catalog_digest

ROLE = "r2_ci_split_role_v1"
MIRROR_GATE = "r2_ci_apply_projection_v1"
ROLE_DDL = (f"CREATE TABLE main.{ROLE}(id INTEGER PRIMARY KEY CHECK(id=1),"
            "placement BLOB NOT NULL CHECK(typeof(placement)='blob' AND length(placement)=16),"
            "role TEXT NOT NULL CHECK(role IN ('episodic','knowledge')))")


@dataclass(frozen=True)
class RolePair:
    placement: bytes
    episodic: bytes
    knowledge: bytes

    def __post_init__(self):
        token(self.placement)
        if any(type(seal) is not bytes or len(seal) != 32 for seal in (self.episodic, self.knowledge)):
            raise ValueError("invalid split catalog seal")


def has_role(db):
    return db.execute("SELECT 1 FROM main.sqlite_schema WHERE name=?", (ROLE,)).fetchone() is not None


def mirror_programs():
    for table in TABLES:
        for action in ("INSERT", "UPDATE", "DELETE"):
            name = f"{table}_{action.lower()}_projection_only"
            sql = (f"CREATE TRIGGER {name} BEFORE {action} ON {table} "
                   f"WHEN {MIRROR_GATE}() IS NOT 1 "
                   "BEGIN SELECT RAISE(ABORT,'canonical mirror belongs to projection'); END")
            yield name, sql


def split_catalog_digest(db):
    """Bind exact DDL and relative trigger order for each SQLite table."""
    digest = hashlib.sha256(b"R2-CI-split-catalog-v1\0" + physical_catalog_digest(db))
    for name, in db.execute("SELECT name FROM main.sqlite_schema WHERE type='trigger' "
                            "ORDER BY tbl_name,rowid"):
        encoded = name.encode("utf-8")
        digest.update(len(encoded).to_bytes(8, "big"))
        digest.update(encoded)
    return digest.digest()


def verify_role(db, pair, role):
    if pair is None:
        if has_role(db):
            raise ValueError("split requires its external placement witness")
        return
    if not has_role(db) or one(db, f"SELECT id,placement,role FROM main.{ROLE}") != (1, pair.placement, role):
        raise ValueError("split role placement differs")
    seal = pair.episodic if role == "episodic" else pair.knowledge
    if split_catalog_digest(db) != seal:
        raise ValueError("split role catalog differs")
    if role == "knowledge":
        for name, sql in mirror_programs():
            if db.execute("SELECT sql FROM main.sqlite_schema WHERE type='trigger' AND name=?",
                          (name,)).fetchone() != (sql,):
                raise ValueError("split knowledge mirror program differs")
    if db.execute("SELECT 1 FROM temp.sqlite_schema LIMIT 1").fetchone():
        raise ValueError("split role contains temporary schema objects")


def install_role(db, placement, role):
    db.execute(ROLE_DDL)
    db.execute(f"INSERT INTO main.{ROLE} VALUES(1,?,?)", (placement, role))
    if role == "knowledge":
        for _, sql in mirror_programs():
            db.execute(sql)
    return split_catalog_digest(db)


@contextmanager
def projection_mutation(db, pair):
    # The full role seal pins these triggers. Only the controlled apply path
    # supplies their connection-local function on enrolled knowledge files.
    if pair is not None:
        db.create_function(MIRROR_GATE, 0, lambda: 1)
    try:
        yield
    finally:
        if pair is not None:
            db.create_function(MIRROR_GATE, 0, None)
