"""Run the native prepared-cut validator on actual Python owner transactions."""
import argparse
import json
from pathlib import Path
import subprocess

from r2_cognitive_group_receipt_boundary_test import (
    GEN, fixture, group, receipts, alter_receipts, project_next, acknowledge_next,
    write_reference_group, replace_reference, deliver_one, projection_mutation,
)

from r2_cognitive_projection_history_audit_test import without_triggers, audit
from r2_cognitive_prepared_cut_verification import E, G, R, image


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
            check("complete seed history", 0, 0, mode="audit")
            with without_triggers(source, R):
                source.execute(f"INSERT INTO {R} VALUES(100,100)")
            check("orphan span at zero cut", 1, mode="history")
            with without_triggers(source, R):
                source.execute(f"DELETE FROM {R} WHERE first=100")
            check("restored zero history", 0, 0, mode="history")
            check("no reservation", 1, mode="read")
            first = group(source, target, delivery, 2)
            check("source pending", 1)
            check("pending source history", 0, first.last, mode="history")
            # Full history is valid while target publication or ACK is pending;
            # that alone never authorizes a current semantic read.
            check("pending current audit", 1, mode="audit")
            project_next(source, target, delivery)
            check("target committed no ack", 1)
            acknowledge_next(source, target, delivery)
            check("ack", 0, first.last)
            second = write_reference_group(source, target, delivery,
                lambda db: replace_reference(db, 1, GEN, 2, 4))
            deliver_one(source, target, delivery)
            check("multi-event group", 0, second.last)
            check("complete multi-event history", 0, second.last, mode="audit")
            audit(source, target, delivery)
            # Alter only an old event, preserving the role catalog and the
            # final acknowledged group's exact receipt and current rows.
            old = source.execute(f"SELECT before_row FROM {E} WHERE sequence=1").fetchone()[0]
            with without_triggers(source, E):
                source.execute(f"UPDATE {E} SET before_row=? WHERE sequence=1", (
                    image(("integer", 2), ("integer", 9), ("integer", 1), ("blob", GEN.hex().upper())),))
            check("limited current check does not hash old event", 0, second.last)
            check("full audit rejects changed old event", 1, mode="audit")
            with without_triggers(source, E):
                source.execute(f"UPDATE {E} SET before_row=? WHERE sequence=1", (old,))
            check("restored old event", 0, second.last, mode="audit")
            event = source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence=1").fetchone()
            with without_triggers(source, E):
                source.execute(f"DELETE FROM {E} WHERE sequence=1")
            check("historical sequence gap", 1, mode="history")
            # INSERT guard requires a real open-group owner; corruption
            # restoration is confined to this explicitly disposable fixture.
            with without_triggers(source, E):
                source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", event)
            check("restored historical sequence", 0, second.last, mode="audit")
            with without_triggers(source, R):
                source.execute(f"INSERT INTO {R} VALUES(100,100)")
            check("orphan span beyond acknowledged head", 1, mode="audit")
            with without_triggers(source, R):
                source.execute(f"DELETE FROM {R} WHERE first=100")
            check("restored span inventory", 0, second.last, mode="audit")
            # Unacknowledged future source work cannot be silently hidden.
            first_pending = group(source, target, delivery, 3)
            check("pending suffix history", 0, first_pending.last, mode="history")
            before = source.execute(f"SELECT digest FROM {G} WHERE first=?", (first_pending.first,)).fetchone()[0]
            with without_triggers(source, G):
                source.execute(f"UPDATE {G} SET digest=? WHERE first=?", (bytes(32), first_pending.first))
            check("pending suffix seal differs", 1, mode="history")
            with without_triggers(source, G):
                source.execute(f"UPDATE {G} SET digest=? WHERE first=?", (before, first_pending.first))
            self_before = receipts(target)
            check("restored pending suffix", 0, first_pending.last, mode="history")
            assert receipts(target) == self_before
            assert deliver_one(source, target, delivery)
            second = first_pending
            check("suffix delivered and audited", 0, second.last, mode="audit")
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
