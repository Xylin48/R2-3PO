#!/usr/bin/env python3
"""Read-only schema dependency report from a verified detached fixture snapshot."""
import argparse
import json
from pathlib import Path
import sys

from r2_cognitive_topology_inventory import ROLES, topology_catalog, index_partition, schema_catalog
from r2_cognitive_runtime_schema import compare_runtime_inventory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import audit_r2_databases as audit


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
            for name, expected_table in OWNERS.items():
                if expected_table not in native[name]["tables"]:
                    raise ValueError("native catalog owner table differs: " + name)
            report["native_owners"] = native
            report["native_catalog_scope"] = (
                "actual sealed native schemas and compiled dependencies; "
                "not a source-declaration or executable-equivalence pass")
        if knowledge_tables:
            report["proposed_index_partition"] = index_partition(report["roles"]["index"], knowledge_tables)
        validate()
        if audit.verify_snapshot_manifest(snapshot) != manifest:
            raise ValueError("snapshot changed during schema catalog inspection")
        report["snapshot_manifest_sha256"] = manifest["manifest_sha256"]
        return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--snapshot", type=Path, required=True)
    parser.add_argument("--knowledge-table", action="append", default=[],
                        help="explicit proposed knowledge-layer table; repeat for the entire partition")
    parser.add_argument("--compare-original-runtime", action="store_true",
                        help="Compare actual catalog with current original runtime source declarations")
    args = parser.parse_args()
    try:
        report = verified_topology_catalog(args.snapshot, args.knowledge_table,
                                           compare_original=args.compare_original_runtime)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(report, indent=2, sort_keys=True))
    return (2 if args.compare_original_runtime and
            report["original_runtime_source_comparison"]["status"] != "matched" else 0)


if __name__ == "__main__":
    raise SystemExit(main())
