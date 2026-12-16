#!/usr/bin/env python3
"""Read-only schema dependency report from a verified detached fixture snapshot."""
import argparse
import json
from pathlib import Path
import sys

from r2_cognitive_topology_inventory import ROLES, topology_catalog, index_partition, schema_catalog, name_key
from r2_cognitive_runtime_schema import compare_runtime_inventory
from r2_cognitive_boundary_catalog import boundary_catalog

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import audit_r2_databases as audit


def native_catalog_completeness(catalogs, owners):
    """Describe unresolved native catalog dependencies separately from derived declarations."""
    if set(catalogs) != set(owners):
        raise ValueError("native catalog requires all five initialized owners")
    roles = {}
    for name, expected in owners.items():
        catalog = catalogs[name]
        tables = {name_key(table) for table in catalog["tables"]}
        if name_key(expected) not in tables:
            raise ValueError("native catalog owner table differs: " + name)
        gaps = {
            "unresolved_foreign_keys": [edge for edge in catalog["foreign_keys"]
                                        if name_key(edge["target"]) not in tables],
            "compile_failures": catalog["compile_failures"],
            "unresolved_schema_accesses": catalog["unresolved_schema_accesses"],
            "unobserved_schema_programs": catalog["unobserved_schema_programs"],
        }
        roles[name] = {"schema_sha256": catalog["schema_sha256"], **gaps,
                       "status": "incomplete" if any(gaps.values()) else "complete"}
    return {"status": "complete" if all(r["status"] == "complete" for r in roles.values()) else "incomplete",
            "roles": roles, "scope": "native schema dependency observations, not executable or source-declaration equivalence"}


def catalog_exit_status(report, *, compare_original=False, include_native=False):
    if compare_original and (report["original_runtime_source_comparison"]["status"] != "matched" or
            report.get("original_application_boundaries", {}).get("status", "matched") != "matched"):
        return 2
    if include_native and report["native_catalog_completeness"]["status"] != "complete":
        return 2
    return 0


def verified_topology_catalog(snapshot: Path, knowledge_tables=(), *, compare_original=False, source_root=None,
                              include_native=False) -> dict:
    """Hold the same cooperating locks as detached restoration."""
    snapshot = snapshot.absolute()
    paths = {name: snapshot / f"Cognitive/{name}.db" for name in ROLES}
    with audit._exclusive_native_directory(snapshot) as native_fd, audit._exclusive_snapshot_directories(
            native_fd, snapshot, paths) as validate:
        manifest = audit.verify_snapshot_manifest(snapshot)
        if manifest["status"] != "verified" or not manifest["cognitive_configured"]:
            raise ValueError("a verified detached snapshot with cognitive scope is required")
        if not all(f"Cognitive/{name}.db" in manifest["present"] for name in ROLES):
            raise ValueError("all three derived roles must be present")
        report = topology_catalog(paths)
        if compare_original:
            root = Path(source_root) if source_root is not None else Path(__file__).resolve().parents[1]
            report["original_runtime_source_comparison"] = compare_runtime_inventory(
                report, source_root=root, complete_objects=True)
        if include_native:
            from r2_cognitive_native_installation_receipt import OWNERS
            if not set(OWNERS) <= set(manifest["present"]):
                raise ValueError("native catalog requires all five initialized owners")
            native = {name: schema_catalog(snapshot / name) for name in OWNERS}
            report["native_catalog_completeness"] = native_catalog_completeness(native, OWNERS)
            report["native_owners"] = native
            report["native_catalog_scope"] = (
                "actual sealed native schemas and compiled dependencies; "
                "not a source-declaration or executable-equivalence pass")
        if compare_original:
            report["original_application_boundaries"] = boundary_catalog(
                root, report["roles"], report.get("native_owners"))
        if knowledge_tables:
            report["proposed_index_partition"] = index_partition(report["roles"]["index"], knowledge_tables)
        validate()
        if audit.verify_snapshot_manifest(snapshot) != manifest:
            raise ValueError("snapshot changed during schema catalog inspection")
        report["snapshot_manifest_sha256"] = manifest["manifest_sha256"]
        return report


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--snapshot", type=Path, required=True)
    parser.add_argument("--knowledge-table", action="append", default=[],
                        help="explicit proposed knowledge-layer table; repeat for the entire partition")
    parser.add_argument("--compare-original-runtime", action="store_true",
                        help="Compare actual catalog with current original runtime source declarations")
    parser.add_argument("--source-root", type=Path,
                        help="Exact archived candidate source for the original initializer declaration comparison")
    parser.add_argument("--include-native", action="store_true",
                        help="Inspect all five actual native owner catalogs and retain unresolved dependencies")
    args = parser.parse_args(argv)
    if args.source_root is not None and not args.compare_original_runtime:
        parser.error("--source-root requires --compare-original-runtime")
    try:
        report = verified_topology_catalog(args.snapshot, args.knowledge_table,
                                           compare_original=args.compare_original_runtime,
                                           source_root=args.source_root, include_native=args.include_native)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(report, indent=2, sort_keys=True))
    return catalog_exit_status(report, compare_original=args.compare_original_runtime,
                               include_native=args.include_native)


if __name__ == "__main__":
    raise SystemExit(main())
