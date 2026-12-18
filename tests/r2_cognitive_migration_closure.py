"""G01/G02: actual startup refusal and initialized catalog on a sealed fixture.

Use only a stopped, disposable compatibility workspace. Every fault is made
in an independent copy; the original directory is retained, never edited.
"""
from contextlib import closing, contextmanager
from itertools import combinations
import hashlib
import json
from pathlib import Path
import shutil
import sqlite3
import stat
import subprocess

from r2_cognitive_native_installation_receipt import OWNERS, INITIALIZED, append_receipt

ROLES = ("workspace", "queue", "index")
WITNESS = ".r2-cognitive-set-v1"
FAULTS = ("missing", "malformed", "wrong-owner")
MODES = ("new-off", "new-on")


def fault_plan():
    return tuple((mode, owner, fault) for mode in MODES for owner in OWNERS for fault in FAULTS)


def image(path):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
        raise ValueError(f"not an independent regular fixture file: {path}")
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    return {"device": info.st_dev, "inode": info.st_ino, "size": info.st_size, "sha256": digest}


def snapshot_mapping():
    return {**{name: Path("R2") / name for name in (*OWNERS, INITIALIZED, WITNESS)},
            **{f"Cognitive/{role}.db": Path(f"cognitive-{role}.db") for role in ROLES}}


def main_images(workspace):
    result = {}
    for name, relative in snapshot_mapping().items():
        path = workspace / relative
        if path.exists() or path.is_symlink():
            result[name] = image(path)
    return result


def action_images(workspace, names):
    return {name: image(workspace / name) for name in names}


def materialize(snapshot, workspace, *, actions=None):
    workspace.mkdir()
    (workspace / "R2").mkdir()
    files = [(snapshot / name, workspace / relative) for name, relative in snapshot_mapping().items()]
    files.extend((source, workspace / name) for name, source in (actions or {}).items())
    for source, destination in files:
        before = image(source)
        with source.open("rb") as original, destination.open("xb") as copy:
            shutil.copyfileobj(original, copy)
        after = image(destination)
        if after["sha256"] != before["sha256"] or after["size"] != before["size"] or (
                after["device"], after["inode"]) == (before["device"], before["inode"]):
            raise ValueError(f"fixture copy differs or aliases original source: {source.name}")


def inject(workspace, owner, fault, saved):
    if owner not in OWNERS or fault not in FAULTS:
        raise ValueError("unknown native fixture fault")
    path = workspace / "R2" / owner
    original = image(path)
    path.rename(saved)
    if fault == "malformed":
        with path.open("xb") as stream:
            stream.write(b"R2 detached malformed database fixture\n")
    elif fault == "wrong-owner":
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("CREATE TABLE not_the_native_owner(value TEXT)")
            db.execute("INSERT INTO not_the_native_owner VALUES ('detached fixture')")
    return original


def refusal_diagnostic(owner, fault, log):
    if "R2-3PO ONLINE" in log or "could not verify the established database set" not in log:
        return False
    if fault == "missing":
        return f"Required initialized database is missing or invalid: {owner}" in log
    if fault == "wrong-owner" and f"Could not verify expected table {OWNERS[owner]}" not in log:
        return False
    return any("Database failed read-only startup verification:" in line and owner in line
               for line in log.splitlines())


@contextmanager
def isolated_workspace(workspace, retained):
    if retained.exists() or retained.is_symlink():
        raise FileExistsError(retained)
    workspace.rename(retained)
    try:
        yield
    finally:
        # Keep even failed private artifacts. Do not delete any unexpected
        # files or overwrite the original while recovering the fixture path.
        if workspace.exists() or workspace.is_symlink():
            workspace.rename(retained.with_name(retained.name + "-interrupted"))
        retained.rename(workspace)


def fresh_plan():
    """Independent first installs, not the in-place legacy transition matrix."""
    return (
        ("old-compile-disabled", "old-off", True, False),
        ("old-enabled", "old-on", True, True),
        ("new-compile-disabled", "new-off", True, False),
        ("new-runtime-disabled", "new-on", False, False),
        ("new-enabled", "new-on", True, True),
    )


def run_fresh_installations(base, workspace, exercise):
    """Run each independent empty-directory install at the compiled workspace path.

    The caller owns the actual executable and restart checks. Retain each
    complete or interrupted private installation, and restore the legacy
    installation without replacing its files.
    """
    base.mkdir()
    evidence = base / "fresh-installation.jsonl"
    plan = fresh_plan()
    original = main_images(workspace)
    append_receipt(evidence, {"status": "started", "planned": plan})
    completed = 0
    try:
        with isolated_workspace(workspace, base / "original-workspace"):
            for label, binary, opted, attached in plan:
                case = base / label
                case.mkdir()
                workspace.mkdir()
                assert not any(workspace.iterdir())
                append_receipt(evidence, {"status": "case-started", "case": label})
                result = exercise(label, binary, opted, attached, workspace, case)
                actual = main_images(workspace)
                expected = set(OWNERS) | {INITIALIZED}
                if attached:
                    expected.update(f"Cognitive/{role}.db" for role in ROLES)
                    # The old revision predates the native cognitive set
                    # witness. Do not impose a new schema on old executables.
                    if binary == "new-on" or WITNESS in actual:
                        expected.add(WITNESS)
                assert set(actual) == expected, (label, set(actual), expected)
                workspace.rename(case / "workspace")
                append_receipt(evidence, {"status": "case-passed", "case": label,
                                          "receipt": result})
                completed += 1
    except BaseException as error:
        append_receipt(evidence, {"status": "failed", "completed": completed,
                                  "type": type(error).__name__, "message": str(error)})
        raise
    finally:
        assert main_images(workspace) == original, "fresh trials changed legacy installation"
    append_receipt(evidence, {"status": "passed", "completed": completed, "expected": len(plan)})
    return completed


def partial_initialization_plan():
    # The original initializer commits index, then queue, then workspace.
    # None of these states has published an established set witness yet.
    return (("index",), ("index", "queue"), ("index", "queue", "workspace"))


def run_partial_initializations(base, workspace, exercise):
    """Preserve every independent partially initialized original-host case."""
    base.mkdir()
    evidence = base / "partial-initialization.jsonl"
    plan = partial_initialization_plan()
    original = main_images(workspace)
    append_receipt(evidence, {"status": "started", "planned": plan})
    completed = 0
    try:
        with isolated_workspace(workspace, base / "original-workspace"):
            for roles in plan:
                label = "-".join(roles)
                case = base / label
                case.mkdir()
                workspace.mkdir()
                append_receipt(evidence, {"status": "case-started", "case": label})
                result = exercise(roles, workspace, case)
                expected = set(snapshot_mapping())
                actual = main_images(workspace)
                if set(actual) != expected:
                    raise ValueError("partial initialization did not establish the complete set")
                require_no_derived_writes(workspace)
                workspace.rename(case / "workspace")
                append_receipt(evidence, {"status": "case-passed", "case": label, "receipt": result})
                completed += 1
    except BaseException as error:
        append_receipt(evidence, {"status": "failed", "completed": completed,
                                  "type": type(error).__name__, "message": str(error)})
        raise
    finally:
        assert main_images(workspace) == original, "partial trials changed original installation"
    append_receipt(evidence, {"status": "passed", "completed": completed, "expected": len(plan)})
    return completed


def run_refusals(base, snapshot, workspace, launch, recover=None, *, action_files=()):
    base.mkdir()
    evidence = base / "native-refusal.jsonl"
    plan = fault_plan()
    append_receipt(evidence, {"status": "started", "planned": plan})
    completed = 0
    original = main_images(workspace)
    original_actions = action_images(workspace, action_files)
    sealed = {name: image(snapshot / name) for name in snapshot_mapping()}
    try:
        source = base / "original-workspace"
        with isolated_workspace(workspace, source):
            actions = {name: source / name for name in action_files}
            for mode, owner, fault in plan:
                case = base / f"{mode}-{owner}-{fault}"
                case.mkdir()
                materialize(snapshot, workspace, actions=actions)
                saved = case / "original-role.db"
                pristine = main_images(workspace)
                kept_actions = action_images(workspace, action_files)
                original_role = inject(workspace, owner, fault, saved)
                before = main_images(workspace)
                code, log = launch(mode, workspace)
                (case / "startup.log").write_text(log, encoding="utf-8")
                after = main_images(workspace)
                if (code != 1 or not refusal_diagnostic(owner, fault, log) or after != before or
                        image(saved) != original_role or action_images(workspace, action_files) != kept_actions):
                    raise AssertionError(f"native refusal failed: {mode}/{owner}/{fault}, exit={code}")
                for name in (".r2-cognitive-set-v1.pending", ".r2-database-set-provision-fresh-v1",
                             ".r2-database-set-provision-legacy-v1", ".r2-database-set-provision-reserved-v1"):
                    marker = workspace / "R2" / name
                    if marker.exists() or marker.is_symlink():
                        raise AssertionError(f"startup refusal created a provisioning witness: {name}")
                # A read-only preflight may create transient empty WAL/SHM,
                # but must not leave durable write payloads in any SQLite role.
                for name in snapshot_mapping().values():
                    path = workspace / name
                    if path.suffix == ".db":
                        for suffix in ("-wal", "-journal"):
                            sidecar = path.with_name(path.name + suffix)
                            if sidecar.exists() and image(sidecar)["size"]:
                                raise AssertionError(f"unexpected SQLite write payload: {sidecar}")
                target = workspace / "R2" / owner
                if target.exists() or target.is_symlink():
                    target.rename(case / "fault-payload.db")
                saved.rename(target)
                if main_images(workspace) != pristine:
                    raise AssertionError("restored private native role differs from its original")
                recovery = None
                # One actual positive recovery per compile mode, on the final
                # restored case for that mode, not another synthetic receipt.
                if recover is not None and owner == tuple(OWNERS)[-1] and fault == FAULTS[-1]:
                    recovery = recover(mode, workspace, case)
                if action_images(workspace, action_files) != kept_actions:
                    raise AssertionError("native recovery changed a prior action file")
                workspace.rename(case / "workspace")
                append_receipt(evidence, {"status": "case-passed", "case": (mode, owner, fault),
                                          "exit": code, "original_role": original_role,
                                          "before": before, "after": after,
                                          "restored": pristine, "recovery": recovery,
                                          "preserved_actions": kept_actions})
                completed += 1
        if (main_images(workspace) != original or action_images(workspace, action_files) != original_actions or
                any(image(snapshot / name) != prior for name, prior in sealed.items())):
            raise AssertionError("original workspace or sealed source changed")
        append_receipt(evidence, {"status": "passed", "completed": completed, "expected": len(plan)})
    except BaseException as error:
        append_receipt(evidence, {"status": "failed", "completed": completed,
                                  "next_case": plan[completed] if completed < len(plan) else None,
                                  "type": type(error).__name__, "message": str(error)})
        raise
    return completed



def derived_fault_plan():
    configurations = (("compile-disabled", "new-off", True),
                      ("runtime-disabled", "new-on", False),
                      ("enabled-refusal", "new-on", True))
    missing = tuple((label, binary, opted, "missing", roles)
                    for label, binary, opted in configurations
                    for count in range(1, len(ROLES) + 1)
                    for roles in combinations(ROLES, count))
    return missing + tuple(("enabled-refusal", "new-on", True, "empty", (role,))
                           for role in ROLES)


def derived_images(workspace):
    return {name: record for name, record in main_images(workspace).items()
            if name == WITNESS or name.startswith("Cognitive/")}


def derived_sidecars(workspace, role):
    path = workspace / f"cognitive-{role}.db"
    return tuple(p for p in (path.with_name(path.name + suffix)
                             for suffix in ("-wal", "-shm", "-journal"))
                 if p.exists() or p.is_symlink())


def require_no_derived_writes(workspace, absent=()):
    pending = workspace / "R2" / (WITNESS + ".pending")
    if pending.exists() or pending.is_symlink():
        raise AssertionError("unexpected derived witness publication")
    for role in ROLES:
        for path in derived_sidecars(workspace, role):
            size = image(path)["size"]
            if role in absent or (not path.name.endswith("-shm") and size):
                raise AssertionError(f"unexpected derived sidecar: {path}")


def run_derived_refusals(base, snapshot, workspace, capture, exercise, reconcile, *, action_files=()):
    """Exercise native continuity with an absent or empty established derived role.

    Each private clone uses the same stopped seal. Never discard native writes
    made during refusal or substitute new identities for the original roles.
    """
    base.mkdir()
    evidence = base / "derived-refusal.jsonl"
    plan = derived_fault_plan()
    original = main_images(workspace)
    original_actions = action_images(workspace, action_files)
    sealed = {name: image(snapshot / name) for name in snapshot_mapping()}
    completed = 0
    append_receipt(evidence, {"status": "started", "planned": plan})
    try:
        source = base / "original-workspace"
        with isolated_workspace(workspace, source):
            actions = {name: source / name for name in action_files}
            for label, binary, opted, fault, roles in plan:
                case = base / ("-".join((label, fault, *roles)))
                case.mkdir()
                materialize(snapshot, workspace, actions=actions)
                kept_actions = action_images(workspace, action_files)
                baseline = capture(workspace)
                pristine = derived_images(workspace)
                require_no_derived_writes(workspace)
                removed = []
                for role in roles:
                    path = workspace / f"cognitive-{role}.db"
                    for member in (path, *derived_sidecars(workspace, role)):
                        before = image(member)
                        saved = case / ("original-" + member.name)
                        member.rename(saved)
                        removed.append((member, saved, before))
                    if fault == "empty":
                        path.touch(exist_ok=False)
                damaged = derived_images(workspace)
                native = exercise(label, binary, opted, workspace, case, baseline)
                after = derived_images(workspace)
                if (after != damaged or action_images(workspace, action_files) != kept_actions or
                        any(image(saved) != prior for _, saved, prior in removed)):
                    raise AssertionError("derived refusal recreated or modified an established owner")
                require_no_derived_writes(workspace, roles if fault == "missing" else ())
                for role in roles:
                    path = workspace / f"cognitive-{role}.db"
                    if fault == "empty":
                        path.rename(case / ("fault-" + path.name))
                    for member in derived_sidecars(workspace, role):
                        member.rename(case / ("fault-" + member.name))
                for member, saved, prior in removed:
                    if member.exists() or member.is_symlink():
                        raise AssertionError("refusal left unexpected replacement")
                    saved.rename(member)
                    if image(member) != prior:
                        raise AssertionError("restored derived file differs")
                if derived_images(workspace) != pristine:
                    raise AssertionError("restored derived role set differs")
                recovered = reconcile(workspace, case, baseline, native)
                if action_images(workspace, action_files) != kept_actions:
                    raise AssertionError("derived recovery changed a prior action file")
                workspace.rename(case / "workspace")
                append_receipt(evidence, {"status": "case-passed",
                    "case": (label, binary, opted, fault, roles),
                    "before": damaged, "after": after, "restored": pristine,
                    "native": native, "reconciliation": recovered, "preserved_actions": kept_actions})
                completed += 1
        if (main_images(workspace) != original or action_images(workspace, action_files) != original_actions or
                any(image(snapshot / name) != prior for name, prior in sealed.items())):
            raise AssertionError("derived trials changed original workspace or seal")
        if completed != len(plan):
            raise AssertionError("derived compatibility plan incomplete")
        append_receipt(evidence, {"status": "passed", "completed": completed, "expected": len(plan)})
    except BaseException as error:
        append_receipt(evidence, {"status": "failed", "completed": completed,
                                  "next_case": plan[completed] if completed < len(plan) else None,
                                  "type": type(error).__name__, "message": str(error)})
        raise
    return completed


def seal_initialized(base, workspace):
    # Lazy imports keep the original matrix independent of optional catalog
    # experiments unless the explicit closure mode is requested.
    from r2_cognitive_topology_report import audit
    snapshot = base / "initialized-catalog-sealed"
    paths = {f"Cognitive/{role}.db": workspace / f"cognitive-{role}.db" for role in ROLES}
    original = main_images(workspace)
    audit.create_snapshot_set(workspace / "R2", snapshot, cognitive_paths=paths)
    seal = audit.verify_snapshot_manifest(snapshot)
    if seal["status"] != "verified" or not seal["cognitive_configured"] or not set(snapshot_mapping()) <= set(seal["present"]):
        raise ValueError("initialized catalog requires complete native and derived source set")
    if main_images(workspace) != original:
        raise ValueError("snapshot changed original source")
    return snapshot, seal


def capture_initialized_catalog(base, snapshot, seal, *, source_root=None):
    from r2_cognitive_topology_report import audit, verified_topology_catalog
    from r2_cognitive_split_index_experiment import EPISODIC
    from r2_cognitive_topology_inventory import index_partition
    report = verified_topology_catalog(snapshot, compare_original=True, source_root=source_root,
                                       include_native=True)
    if report["snapshot_manifest_sha256"] != seal["manifest_sha256"]:
        raise ValueError("catalog was not observed from the selected initialized snapshot")
    report["proposed_index_partition"] = index_partition(
        report["roles"]["index"], set(report["roles"]["index"]["tables"]) - EPISODIC)
    if audit.verify_snapshot_manifest(snapshot) != seal:
        raise ValueError("catalog inspection changed original source or seal")
    with (base / "initialized-catalog.json").open("x", encoding="utf-8") as stream:
        json.dump(report, stream, indent=2, sort_keys=True, allow_nan=False)
        stream.write("\n")
    return report


def run_closure(base, workspace, binaries, runtime_environment, recover=None, *, source_root=None,
                derived_callbacks=None, fresh_installations=None, partial_initializations=None,
                legacy_duplicates=(), action_files=()):
    if len(action_files) != len(set(action_files)) or any(
            Path(name).name != name or not name.startswith("compatibility-") or not name.endswith(".txt")
            for name in action_files):
        raise ValueError("invalid prior compatibility action inventory")
    initialization = {}
    if fresh_installations is not None:
        duplicates = sorted(legacy_duplicates)
        if (fresh_installations.get("installations") != len(fresh_plan()) or
                fresh_installations.get("executable_starts") != 2 * len(fresh_plan()) or
                len(duplicates) != 2 or len(set(duplicates)) != 2 or
                any(type(event) is not int or event <= 0 for event in duplicates)):
            raise ValueError("incomplete first-install or legacy migration evidence")
        if partial_initializations is not None and (
                type(partial_initializations.get("installations")) is not int or
                partial_initializations["installations"] != len(partial_initialization_plan()) or
                partial_initializations.get("executable_starts") != 3 * len(partial_initialization_plan())):
            raise ValueError("incomplete partial-initialization evidence")
        initialization = {"fresh_installations": fresh_installations,
                          **({"partial_initializations": partial_initializations}
                             if partial_initializations is not None else {}),
                          "legacy_duplicate_events": duplicates,
                          "disabled_history_reconciled": True}
    elif legacy_duplicates:
        raise ValueError("legacy migration evidence requires completed first-install matrix")
    snapshot, seal = seal_initialized(base, workspace)
    catalog_status = "unverified"
    native_catalog_status = "unverified"
    catalog_error = None
    try:
        catalog = capture_initialized_catalog(base, snapshot, seal, source_root=source_root)
        catalog_status = catalog["original_runtime_source_comparison"]["status"]
        boundary_status = catalog.get("original_application_boundaries", {}).get("status", "unverified")
        if boundary_status != "matched":
            catalog_status = "incomplete-application-boundaries"
        native_catalog_status = catalog["native_catalog_completeness"]["status"]
    except Exception as error:
        # A failed catalog inspection is not a reason to skip independent
        # native refusal trials on an independently verified source seal.
        catalog_error = {"type": type(error).__name__, "message": str(error)}
        from r2_cognitive_topology_report import audit
        if audit.verify_snapshot_manifest(snapshot) != seal:
            raise ValueError("cannot use changed source seal for refusal trials") from error

    def launch(mode, directory):
        # The ordinary compatibility runner already owns the exact binaries.
        # No model request is expected before a native startup refusal.
        env = runtime_environment(directory, mode == "new-on")
        child = subprocess.run([str(binaries[mode])], cwd=directory, env=env,
                               input="exit\n", text=True, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, timeout=90)
        return child.returncode, child.stdout

    count = run_refusals(base / "native-refusal", snapshot, workspace, launch, recover, action_files=action_files)
    derived_count = None
    if derived_callbacks is not None:
        derived_count = run_derived_refusals(base / "derived-refusal", snapshot, workspace,
                                            *derived_callbacks, action_files=action_files)
    from r2_cognitive_topology_report import audit
    if audit.verify_snapshot_manifest(snapshot) != seal:
        raise ValueError("refusal trials changed the original seal")
    result = {"catalog_status": catalog_status, "native_catalog_status": native_catalog_status,
            "catalog_error": catalog_error,
            "native_refusal_cases": count, "expected_refusal_cases": len(fault_plan()),
            "recovery_cases": len(MODES) if recover is not None else 0,
            "derived_refusal_cases": derived_count,
            "expected_derived_cases": len(derived_fault_plan()) if derived_callbacks is not None else None,
            "derived_recovery_cases": derived_count,
            **initialization,
            "scope": "candidate initialized three-role catalog, native refusal and optional derived refusal/reconciliation; not topology equivalence"}
    with (base / "migration-closure.json").open("x", encoding="utf-8") as stream:
        json.dump(result, stream, indent=2, sort_keys=True, allow_nan=False)
        stream.write("\n")
    return result
