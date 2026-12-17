"""G11 physical cost fixture: real private SQLite files, not native R2."""
from contextlib import closing
from copy import deepcopy
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_layout_cost import ROLE_NAMES, physical_copy_cost, summarize_costs

SEAL = "a" * 64


def backup(source, target):
    with closing(sqlite3.connect(source.as_uri() + "?mode=ro", uri=True)) as src, \
            closing(sqlite3.connect(target)) as dst:
        src.backup(dst)
        dst.commit()
        dst.execute("PRAGMA journal_mode=DELETE")


def image(path):
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        return list(db.iterdump())


class PhysicalCostTest(unittest.TestCase):
    def test_stopped_private_copy_and_complete_comparison(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            trials = []
            for layout, roles in ROLE_NAMES.items():
                run = root / layout
                run.mkdir()
                paths = {role: role + ".db" for role in roles}
                for role, name in paths.items():
                    with closing(sqlite3.connect(run / name)) as db:
                        db.execute("CREATE TABLE fixture(id INTEGER PRIMARY KEY, payload TEXT)")
                        db.execute("INSERT INTO fixture VALUES(1,?)", (role,))
                        db.commit()
                original = {role: (run / name).read_bytes() for role, name in paths.items()}
                cost = physical_copy_cost(run, paths, run / "cost", backup, image,
                                          layout=layout, assembly_ns=123, source_seal=SEAL)
                self.assertEqual(set(cost["roles"]), set(roles))
                self.assertEqual(original, {role: (run / name).read_bytes() for role, name in paths.items()})
                trials.append({"boundary": 1, "journal": "DELETE", "layout": layout,
                               "physical_cost": cost})
            seeds = {"1": {"seal": {"manifest_sha256": SEAL}}}
            rows = summarize_costs(trials, seeds, required=True)
            self.assertEqual(len(rows), 3)
            self.assertTrue(all(row["costs"]["assembly_ns"]["median"] == 123 for row in rows))
            for mutate in (
                lambda t: t[0].pop("physical_cost"),
                lambda t: t[0]["physical_cost"].update(restore_ns=True),
                lambda t: t[0]["physical_cost"].update(source_manifest_sha256="b"*64),
                lambda t: t[0]["physical_cost"]["roles"].clear(),
            ):
                changed = deepcopy(trials)
                mutate(changed)
                with self.assertRaises(ValueError):
                    summarize_costs(changed, seeds, required=True)

    def test_refuse_changed_image_or_alias(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source.db"
            with closing(sqlite3.connect(source)) as db:
                db.execute("CREATE TABLE fixture(id INTEGER)")
                db.execute("INSERT INTO fixture VALUES(1)")
                db.commit()
            def changed(src, dst):
                backup(src, dst)
                with closing(sqlite3.connect(dst)) as db:
                    db.execute("DELETE FROM fixture")
                    db.commit()
            with self.assertRaisesRegex(ValueError, "checkpoint physical role image differs"):
                physical_copy_cost(root, {"combined": source.name}, root / "bad", changed, image,
                                   layout="one", assembly_ns=0, source_seal=SEAL)
            alias = root / "alias.db"
            alias.symlink_to(source)
            with self.assertRaisesRegex(ValueError, "invalid physical cost source"):
                physical_copy_cost(root, {"combined": alias.name}, root / "alias", backup, image,
                                   layout="one", assembly_ns=0, source_seal=SEAL)

    def test_historical_cost_absence_is_not_zero(self):
        self.assertIsNone(summarize_costs([{}], {}, required=False))
        with self.assertRaises(ValueError):
            summarize_costs([{}], {}, required=True)


if __name__ == "__main__":
    unittest.main()
