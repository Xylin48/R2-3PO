"""Verify detached assembly of the complete prepared cognitive role catalog."""
import argparse
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import subprocess

from r2_cognitive_single_file import (
    ROLE_LOCAL_TABLES, ROLE_LOCAL_TRIGGERS, PREFIX, ROLES, audit, from_snapshot,
)
from r2_cognitive_topology_inventory import schema_catalog
from r2_cognitive_topology_report import verified_topology_catalog


def compare_dependencies(original, merged):
    """Compare SQLite-resolved dependencies under the explicit renames."""
    ownership = {
        "foreign_keys": ("source", "target"),
        "compiled_accesses": ("source", "target"),
        "unresolved_schema_accesses": ("source", "target"),
    }
    for key in ("compile_failures", "unobserved_schema_programs", "unsupported_view_operations"):
        if any(catalog[key] for catalog in [merged, *original.values()]):
            raise ValueError(f"prepared catalog has unverified program operations: {key}")
    for key, identifiers in ownership.items():
        expected = set()
        for role, catalog in original.items():
            renames = {name: PREFIX[role] + name
                       for name in set(ROLE_LOCAL_TABLES) | ROLE_LOCAL_TRIGGERS} if role in PREFIX else {}
            for edge in catalog[key]:
                expected.add(tuple(sorted(
                    (field, renames.get(value, value) if field in identifiers else value)
                    for field, value in edge.items()
                )))
        actual = {tuple(sorted(edge.items())) for edge in merged[key]}
        if actual != expected:
            raise ValueError(f"merged catalog {key}: missing={sorted(expected-actual)!r}; "
                             f"unexpected={sorted(actual-expected)!r}")


def seed_manifest(db, table, note):
    db.execute(
        f"INSERT INTO {table}(workspace,receipt,thread,version,start_version,candidate,target,journal,"
        "review,inventory,chain,digest,source_count,root_count,page_count,decision_note,operation_digest) "
        "VALUES(randomblob(16),1,1,2,1,1,randomblob(16),randomblob(16),zeroblob(32),zeroblob(32),"
        "zeroblob(32),zeroblob(32),4,4,2,?,zeroblob(32))", (note,)
    )


def verify_role_rows(database):
    with closing(sqlite3.connect(database.resolve().as_uri() + "?mode=ro", uri=True)) as sealed:
        with closing(sqlite3.connect(":memory:")) as db:
            sealed.backup(db)
            db.execute("PRAGMA foreign_keys=ON")
            for role, prefix in PREFIX.items():
                payload = db.execute(f"SELECT id,decision_note FROM {prefix}ci_cumulative_manifest").fetchall()
                witness = db.execute(f"SELECT receipt FROM {prefix}ci_cumulative_manifest_identity").fetchall()
                if payload != [(1, role)] or witness != [(1,)]:
                    raise ValueError(f"manifest payload or original receipt lost: {role}")
            seed_manifest(db, "r2w_ci_cumulative_manifest", "new workspace fixture")
            for role, prefix in PREFIX.items():
                expected = [(1,), (2,)] if role == "workspace" else [(1,)]
                ids = db.execute(f"SELECT id FROM {prefix}ci_cumulative_manifest ORDER BY id").fetchall()
                witnesses = db.execute(f"SELECT count(*) FROM {prefix}ci_cumulative_manifest_identity").fetchone()
                expected_epoch = 3 if role == "workspace" else 5
                epoch = db.execute(f"SELECT serial FROM {prefix}ci_extended_audit_epoch WHERE scope=0").fetchone()
                if ids != expected or witnesses != (len(expected),) or epoch != (expected_epoch,):
                    raise ValueError(f"detached role state crossed namespace: {role}")


def run_prepared(root: Path, prepare: Path, probe: Path, *, env, timeout):
    source = root / "source"
    paths = {role: source / f"Cognitive/{role}.db" for role in ROLES}
    (source / "Cognitive").mkdir(parents=True)
    subprocess.run([prepare, source, *paths.values()], cwd=root, env=env, timeout=timeout, check=True)
    for role, serial in (("workspace", 3), ("index", 5)):
        with closing(sqlite3.connect(paths[role])) as db, db:
            seed_manifest(db, "ci_cumulative_manifest", role)
            db.execute("INSERT INTO main.ci_extended_audit_epoch VALUES(0,?)", (serial,))
    snapshot = root / "sealed"
    audit.create_snapshot_set(source, snapshot, cognitive_paths={
        f"Cognitive/{role}.db": path for role, path in paths.items()
    })
    baseline = verified_topology_catalog(snapshot)
    candidate = root / "detached.db"
    assembly = from_snapshot(snapshot, candidate)
    compare_dependencies(baseline["roles"], schema_catalog(candidate))
    verify_role_rows(candidate)
    if audit.verify_snapshot_manifest(snapshot)["manifest_sha256"] != assembly["source_manifest_sha256"]:
        raise ValueError("assembly report does not name the verified source")
    run_probe(root, probe, candidate, assembly, ["--exercise"], env, timeout)


def run_probe(root, probe, candidate, assembly, options, env, timeout):
    subprocess.run([probe, candidate, assembly["source_manifest_sha256"], assembly["physical_catalog_sha256"],
                    *(assembly["source_schema_sha256"][role] for role in ROLES), *assembly["lineage"],
                    *options], cwd=root, env=env, timeout=timeout, check=True)


def run_extended_delivery(root: Path, seed: Path, probe: Path, *, env, timeout):
    fixture = root / "extended"
    fixture.mkdir()
    subprocess.run([seed, "--seed-compatibility", fixture, "1"], cwd=root, env=env, timeout=timeout, check=True)
    snapshot = root / "extended-sealed"
    paths = {f"Cognitive/{role}.db": fixture / ("work" if role == "workspace" else role) for role in ROLES}
    audit.create_snapshot_set(fixture, snapshot, cognitive_paths=paths)
    candidate = root / "extended-detached.db"
    assembly = from_snapshot(snapshot, candidate)
    run_probe(root, probe, candidate, assembly, ["--exercise-delivery", fixture / "native.db"], env, timeout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prepare", type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--probe", type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--seed-builder", type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--output-dir", type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--timeout", type=int, default=900)
    args = parser.parse_args()
    if args.timeout <= 0 or not args.output_dir.is_dir() or any(args.output_dir.iterdir()):
        parser.error("positive timeout and empty private output directory required")
    env = os.environ.copy()
    run_prepared(args.output_dir, args.prepare, args.probe, env=env, timeout=args.timeout)
    run_extended_delivery(args.output_dir, args.seed_builder, args.probe, env=env, timeout=args.timeout)


if __name__ == "__main__":
    main()
