"""Run the native prepared-cut validator on actual Python owner transactions."""
import argparse
import json
from pathlib import Path
import subprocess

from r2_cognitive_group_receipt_boundary_test import (
    GEN, fixture, group, receipts, alter_receipts, project_next, acknowledge_next,
    write_reference_group, replace_reference, deliver_one, projection_mutation,
)


def run(binary):
    binary = Path(binary).resolve(strict=True)
    checks = 0
    for journal in ("DELETE", "WAL"):
        with fixture(journal) as (root, source, target, delivery):
            manifest = root / "manifest.json"
            manifest.write_text(json.dumps({
                "format": 3, "placement": delivery.pair.placement.hex(),
                "delivery": [v.hex() for v in delivery.identity()],
                "catalogs": {"episodic": delivery.pair.episodic.hex(),
                             "knowledge": delivery.pair.knowledge.hex()},
            }, sort_keys=True) + "\n", encoding="utf-8")

            def check(label, expected, position=None, mode="write"):
                nonlocal checks
                result = subprocess.run([
                    str(binary), str(manifest), str(root / "source.db"),
                    str(root / "target.db"), mode,
                ], capture_output=True, text=True, timeout=30)
                if result.returncode != expected or (
                    position is not None and result.stdout.strip() != str(position)
                ):
                    raise AssertionError((journal, label, result))
                checks += 1
                print(journal, label, "PASS")

            check("seed", 0, 0)
            check("no reservation", 1, mode="read")
            first = group(source, target, delivery, 2)
            check("source pending", 1)
            project_next(source, target, delivery)
            check("target committed no ack", 1)
            acknowledge_next(source, target, delivery)
            check("ack", 0, first.last)
            second = write_reference_group(source, target, delivery,
                lambda db: replace_reference(db, 1, GEN, 2, 4))
            deliver_one(source, target, delivery)
            check("multi-event group", 0, second.last)
            original = receipts(target)
            alter_receipts(target, [(original[0][0], original[-1][1],
                                    original[0][2], original[-1][3])])
            check("merged receipts", 1)
            alter_receipts(target, original)
            check("restored receipts", 0, second.last)
            with projection_mutation(target, delivery.pair):
                target.execute("UPDATE ci_ref SET native_id=9")
            check("divergent rows", 1)
            with projection_mutation(target, delivery.pair):
                target.execute("UPDATE ci_ref SET native_id=4")
            check("restored rows", 0, second.last)
    print(f"{checks} native cross-language checks passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", help="compiled cognitive_prepared_cut_runtime")
    run(parser.parse_args().binary)
