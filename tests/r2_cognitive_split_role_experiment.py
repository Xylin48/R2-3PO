"""External placement witness for enrolled, detached split-index roles."""
from dataclasses import dataclass

from r2_cognitive_projection_experiment import one, token
from r2_cognitive_single_file import physical_catalog_digest

ROLE = "r2_ci_split_role_v1"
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


def verify_role(db, pair, role):
    if pair is None:
        if has_role(db):
            raise ValueError("split requires its external placement witness")
        return
    if not has_role(db) or one(db, f"SELECT id,placement,role FROM main.{ROLE}") != (1, pair.placement, role):
        raise ValueError("split role placement differs")
    seal = pair.episodic if role == "episodic" else pair.knowledge
    if physical_catalog_digest(db) != seal:
        raise ValueError("split role catalog differs")
    if db.execute("SELECT 1 FROM temp.sqlite_schema LIMIT 1").fetchone():
        raise ValueError("split role contains temporary schema objects")


def install_role(db, placement, role):
    db.execute(ROLE_DDL)
    db.execute(f"INSERT INTO main.{ROLE} VALUES(1,?,?)", (placement, role))
    return physical_catalog_digest(db)
