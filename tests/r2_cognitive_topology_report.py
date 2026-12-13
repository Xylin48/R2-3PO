#!/usr/bin/env python3
"""Read-only schema dependency report from a verified detached fixture snapshot."""
import argparse
import json
from pathlib import Path
import sys

from r2_cognitive_topology_inventory import ROLES, topology_catalog, index_partition

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import audit_r2_databases as audit


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--snapshot", type=Path, required=True)
    parser.add_argument("--knowledge-table", action="append", default=[],
                        help="explicit proposed knowledge-layer table; repeat for the entire partition")
    args = parser.parse_args()
    manifest = audit.verify_snapshot_manifest(args.snapshot)
    if manifest["status"] != "verified" or not manifest["cognitive_configured"]:
        parser.error("a verified detached snapshot with cognitive scope is required")
    paths = {name: args.snapshot / f"Cognitive/{name}.db" for name in ROLES}
    if not all(f"Cognitive/{name}.db" in manifest["present"] for name in ROLES):
        parser.error("all three derived roles must be present")
    report = topology_catalog(paths)
    if args.knowledge_table:
        report["proposed_index_partition"] = index_partition(report["roles"]["index"], args.knowledge_table)
    if audit.verify_snapshot_manifest(args.snapshot) != manifest:
        raise RuntimeError("snapshot changed during schema catalog inspection")
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
