"""G02 boundary-ledger checks using real private catalogs and fixture sources.

Fixture source pins exercise the exact reader and mismatch reporting;
the reviewed production pins and actual initialized host are separate.
"""
from contextlib import closing
import hashlib
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

from r2_cognitive_boundary_catalog import BOUNDARIES, SOURCE_BLOBS, boundary_catalog

NATIVE_ROLE = "r2_memory.db"
PENDING = "r2_log_pending_conversations"
TURN_BOUNDARY = "native_turn_acceptance_and_archive"


def blob(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()


class BoundaryCatalogTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        symbols = {name: set() for name in SOURCE_BLOBS}
        objects = {}
        for _, locations, references, _ in BOUNDARIES:
            for name, symbol in locations:
                symbols[name].add(symbol)
            for role, names in references:
                objects.setdefault(role, set()).update(names.split())
        fixture_pins = {}
        for name, names in symbols.items():
            data = "".join("void " + symbol + "(void) {}\n" for symbol in sorted(names)).encode("ascii")
            (self.root / name).write_bytes(data)
            fixture_pins[name] = blob(data)
        pins = patch.dict(SOURCE_BLOBS, fixture_pins, clear=True)
        pins.start()
        self.addCleanup(pins.stop)
        self.catalogs = {}
        for role, names in objects.items():
            path = self.root / (role + ".sqlite")
            with closing(sqlite3.connect(path)) as db:
                for name in sorted(names):
                    db.execute('CREATE TABLE "' + name + '"(id INTEGER PRIMARY KEY)')
                db.commit()
            self.catalogs[role] = path

    def catalog(self, native=True):
        observed = {}
        for role, path in self.catalogs.items():
            with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)) as db:
                observed[role] = {"tables": [row[0] for row in db.execute(
                    "SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name")]}
        life = observed.pop(NATIVE_ROLE)
        return boundary_catalog(self.root, observed, {NATIVE_ROLE: life} if native else None)

    def test_complete_catalog_distinguishes_acceptance_and_publication(self):
        result = self.catalog()
        self.assertEqual(result["status"], "matched")
        self.assertTrue(result["native_catalog_observed"])
        row = next(row for row in result["boundaries"] if row["boundary"] == TURN_BOUNDARY)
        self.assertIn({"role": NATIVE_ROLE, "table": PENDING}, row["observed_tables"])
        self.assertIn("separate transaction", row["transaction_order"])
        self.assertIn("log_publish_conversation_archive_locked",
                      {item["symbol"] for item in row["source_locations"]})
        self.assertIn("r2_evidence_read_snapshot_budget_mode_sqlite",
                      {item["symbol"] for item in row["source_locations"]})
        self.assertFalse(any(row["missing_tables"] or row["unobserved_tables"]
                             for row in result["boundaries"]))

    def test_missing_pending_owner_cannot_pass_actual_catalog(self):
        with closing(sqlite3.connect(self.catalogs[NATIVE_ROLE])) as db:
            db.execute('DROP TABLE "' + PENDING + '"')
            db.commit()
        result = self.catalog()
        self.assertEqual(result["status"], "different")
        for label in (TURN_BOUNDARY, "historical_admission", "consolidation",
                      "foreground_read_and_offer", "extended_stage_and_publish_ack"):
            row = next(row for row in result["boundaries"] if row["boundary"] == label)
            self.assertIn({"role": NATIVE_ROLE, "table": PENDING}, row["missing_tables"])

    def test_unobserved_native_catalog_is_not_an_observed_native_pass(self):
        result = self.catalog(native=False)
        self.assertEqual(result["status"], "matched")
        self.assertFalse(result["native_catalog_observed"])
        row = next(row for row in result["boundaries"] if row["boundary"] == TURN_BOUNDARY)
        self.assertIn({"role": NATIVE_ROLE, "table": PENDING}, row["unobserved_tables"])
        self.assertEqual(row["observed_tables"], [])

    def test_modified_native_reader_cannot_reuse_reviewed_source_identity(self):
        reader = self.root / "r2_evidence_sqlite.h"
        reader.write_bytes(reader.read_bytes() + b"/* changed */\n")
        result = self.catalog()
        self.assertEqual(result["status"], "different")
        self.assertIn("boundary source review differs: r2_evidence_sqlite.h", result["errors"])
        reader.unlink()
        result = self.catalog()
        self.assertIn("missing reviewed boundary source: r2_evidence_sqlite.h", result["errors"])
        self.assertIn(TURN_BOUNDARY + ": missing source symbol r2_evidence_read_snapshot_budget_mode_sqlite",
                      result["errors"])


if __name__ == "__main__":
    unittest.main()
