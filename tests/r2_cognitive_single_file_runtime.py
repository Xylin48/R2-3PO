"""Verify detached assembly of the complete prepared cognitive role catalog."""
import argparse
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import subprocess

from r2_cognitive_single_file import (
    PREFIX, ROLES, audit, compare_dependencies, from_snapshot, physical_catalog_digest,
)
from r2_cognitive_topology_inventory import schema_catalog
from r2_cognitive_topology_report import verified_topology_catalog
from r2_cognitive_table_image import logical_image, configure_journal, require_journal
from r2_cognitive_layout_outcome import original, decision, stage, outcome, native_input_receipt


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
    # A matching external seal must not bypass ambiguity in the original
    # runtime-set object lookup. SQLite lets a trigger share a table name.
    ambiguous = root / "ambiguous-runtime-set.db"
    with (closing(sqlite3.connect(candidate.resolve().as_uri() + "?mode=ro", uri=True)) as original,
          closing(sqlite3.connect(ambiguous)) as clone, clone):
        original.backup(clone)
        clone.execute("CREATE TRIGGER CI_RUNTIME_SET_V1 AFTER INSERT ON ci_runtime_set_v1 BEGIN SELECT 1; END;")
        assert clone.execute("SELECT count(*) FROM main.sqlite_schema "
                             "WHERE name='ci_runtime_set_v1' COLLATE NOCASE").fetchone() == (2,)
        catalog = physical_catalog_digest(clone)
        clone.execute("UPDATE r2_ci_layout_source_v1 SET catalog=?", (catalog,))
    try:
        run_probe(root, probe, ambiguous, {**assembly, "physical_catalog_sha256": catalog.hex()},
                  [], env, timeout)
    except subprocess.CalledProcessError as error:
        if error.returncode != 1:
            raise
    else:
        raise AssertionError("resealed ambiguous runtime-set identity was accepted")
    # Do not mutate the assembled original fixture. Each journal mode
    # receives its own independently assembled, bound disk owner.
    seal = audit.verify_snapshot_manifest(snapshot)
    for journal in ("DELETE", "WAL"):
        durable = root / ("durable-" + journal.lower() + ".db")
        binding = from_snapshot(snapshot, durable)
        configure_journal(root, (durable.name,), journal)
        run_probe(root, probe, durable, binding, ["--exercise-durable"], env, timeout)
        require_journal(root, (durable.name,), journal)
        if audit.verify_snapshot_manifest(snapshot) != seal:
            raise ValueError("durable single-file exercise changed original source seal")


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
    run_extended_disk_cuts(root, fixture, snapshot, probe, env=env, timeout=timeout)


def extended_cut_image(path):
    with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("BEGIN")
        return (decision(db), stage(db, "r2w_"), stage(db, "r2i_"), *(
            db.execute("SELECT * FROM main." + table + " ORDER BY " + order).fetchall()
            for table, order in (("ci_extended_result_v1", "id"),
                                 ("ci_extended_delivery_proof_v1", "manifest"),
                                 ("ci_extended_delivery_source_v1", "manifest,position"))))


def run_extended_disk_cuts(root, fixture, snapshot, probe, *, env, timeout):
    # Use the same original accepted decision, not fabricated destination rows.
    seed = original(fixture / "work")
    native = fixture / "native.db"
    native_before = native_input_receipt(native, None)
    seal = audit.verify_snapshot_manifest(snapshot)
    for journal in ("DELETE", "WAL"):
        candidate = root / ("extended-cuts-" + journal.lower() + ".db")
        assembly = from_snapshot(snapshot, candidate)
        configure_journal(root, (candidate.name,), journal)
        initial = extended_cut_image(candidate)
        if initial != (seed[0], seed[1], ([], [], []), [], [], []):
            raise ValueError("single-file extended initial boundary differs")
        for mode in ("prefix", "verified", "publish-deny", "publish", "ack-deny", "ack", "idle"):
            before = logical_image(candidate)
            run_probe(root, probe, candidate, assembly,
                      ["--exercise-extended-cut", native, mode], env, timeout)
            require_journal(root, (candidate.name,), journal)
            row, source, dest, results, proofs, observations = extended_cut_image(candidate)
            applied = mode in ("ack", "idle")
            if row != (*seed[0][:-1], 2 if applied else 1) or source != seed[1]:
                raise ValueError("original decision or source stage changed at " + mode)
            if mode == "prefix":
                if len(dest[0]) != 1 or dest[1] != source[1][:2] or dest[2]:
                    raise ValueError("retained two-frame prefix differs")
            elif dest != source:
                raise ValueError("independently verified destination differs at " + mode)
            published = mode in ("publish", "ack-deny", "ack", "idle")
            if len(results) != int(published) or len(proofs) != int(published):
                raise ValueError("unexpected durable publication at " + mode)
            if mode in ("prefix", "verified") and observations:
                raise ValueError("transfer-only cut fabricated native observations")
            if mode == "publish":
                committed = results, proofs, observations
                if not observations:
                    raise ValueError("published extended operation lacks source observations")
            elif published and (results, proofs, observations) != committed:
                raise ValueError("extended ACK or replay changed committed publication")
            if mode in ("ack-deny", "idle") and logical_image(candidate) != before:
                raise ValueError("refused or idle extended replay changed durable image")
            if applied:
                outcome(candidate, candidate, seed, combined=True)
            if (native_input_receipt(native, native_before["journal"], native_before) != native_before or
                    audit.verify_snapshot_manifest(snapshot) != seal):
                raise ValueError("single-file extended cut changed original native input or seal")
        print(f"PASS single-file extended/{journal}: prefix, verification, publication refusal, ACK refusal, reopen replay")


def knowledge_image(path, receipt, workspace):
    with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("BEGIN")
        cursor = db.execute("SELECT * FROM ci_concept_knowledge_intent WHERE receipt=?", (receipt,))
        rows = cursor.fetchall()
        if len(rows) != 1:
            raise ValueError("knowledge fixture receipt missing or ambiguous")
        intent = dict(zip((column[0] for column in cursor.description), rows[0]))
        state = intent.pop("state")
        result = db.execute("SELECT * FROM ci_knowledge_result WHERE workspace=? AND receipt=?",
                            (workspace, receipt)).fetchall()
        if len(result) > 1:
            raise ValueError("duplicate knowledge result")
        sources = db.execute(
            "SELECT s.* FROM ci_knowledge_result_source s JOIN ci_knowledge_result r ON r.id=s.result "
            "WHERE r.workspace=? AND r.receipt=? ORDER BY s.slot",
            (workspace, receipt)).fetchall()
        manifest = db.execute(
            "SELECT * FROM r2i_ci_cumulative_manifest WHERE workspace=? AND receipt=?",
            (workspace, receipt)).fetchall()
        return state, intent, result, sources, manifest


def run_knowledge_delivery(root, bounded_seed, cumulative_seed, probe, *, env, timeout):
    for kind in ("reaffirm", "adopt", "cumulative"):
        fixture = root / ("knowledge-" + kind)
        fixture.mkdir()
        seed = cumulative_seed if kind == "cumulative" else bounded_seed
        result = subprocess.run([seed, "--seed-prepared-" + kind, fixture],
                                cwd=root, env=env, timeout=timeout, check=True,
                                capture_output=True, text=True)
        receipt = int(result.stdout.splitlines()[-1])
        if receipt <= 0:
            raise ValueError("invalid original knowledge seed receipt")
        native = fixture / "native.db"
        native_before = logical_image(native)
        native_bytes = native.read_bytes()
        snapshot = root / ("knowledge-" + kind + "-sealed")
        paths = {f"Cognitive/{role}.db": fixture / ("work" if role == "workspace" else role)
                 for role in ROLES}
        audit.create_snapshot_set(fixture, snapshot, cognitive_paths=paths)
        original_seal = audit.verify_snapshot_manifest(snapshot)
        for journal in ("DELETE", "WAL"):
            candidate = root / f"knowledge-{kind}-{journal.lower()}.db"
            assembly = from_snapshot(snapshot, candidate)
            configure_journal(candidate.parent, (candidate.name,), journal)
            workspace = bytes.fromhex(assembly["lineage"][0])
            initial = knowledge_image(candidate, receipt, workspace)
            if initial[0] != 1 or any(initial[2:]):
                raise ValueError("original knowledge intent not pending before delivery")
            for mode, state, published in (("publish-deny", 1, False), ("ack-deny", 1, True),
                                           ("resume", 2, True), ("idle", 2, True)):
                # Each child closes the physical connection; no in-memory
                # sweep/selection survives a durable publication cut.
                run_probe(root, probe, candidate, assembly,
                          ["--exercise-knowledge", native, str(receipt), mode], env, timeout)
                require_journal(candidate.parent, (candidate.name,), journal)
                observed = knowledge_image(candidate, receipt, workspace)
                if (observed[0] != state or observed[1] != initial[1] or
                        bool(observed[2]) != published or bool(observed[3]) != published or
                        bool(observed[4]) != (published and kind == "cumulative")):
                    raise ValueError("original single-file knowledge disposition differs")
                if mode == "ack-deny":
                    committed = observed[2:]
                elif mode in ("resume", "idle") and observed[2:] != committed:
                    raise ValueError("single-file knowledge replay changed committed evidence")
                if (logical_image(native) != native_before or native.read_bytes() != native_bytes or
                        audit.verify_snapshot_manifest(snapshot) != original_seal):
                    raise ValueError("single-file knowledge delivery changed source or seal")
            print(f"PASS single-file {kind}/{journal}: publication refusal, durable ACK refusal and exact reopen replay")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prepare", type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--probe", type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--seed-builder", type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--bounded-seed", type=lambda value: Path(value).resolve())
    parser.add_argument("--cumulative-seed", type=lambda value: Path(value).resolve())
    parser.add_argument("--output-dir", type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--timeout", type=int, default=900)
    args = parser.parse_args()
    if args.timeout <= 0 or not args.output_dir.is_dir() or any(args.output_dir.iterdir()):
        parser.error("positive timeout and empty private output directory required")
    if bool(args.bounded_seed) != bool(args.cumulative_seed):
        parser.error("bounded and cumulative seed builders must be supplied together")
    env = os.environ.copy()
    run_prepared(args.output_dir, args.prepare, args.probe, env=env, timeout=args.timeout)
    run_extended_delivery(args.output_dir, args.seed_builder, args.probe, env=env, timeout=args.timeout)
    if args.bounded_seed is not None:
        run_knowledge_delivery(args.output_dir, args.bounded_seed, args.cumulative_seed, args.probe,
                               env=env, timeout=args.timeout)


if __name__ == "__main__":
    main()
