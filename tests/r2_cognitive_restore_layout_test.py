from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from r2_cognitive_restore_layout import fixture_layout, REQUIRED, OPTIONAL, digest


class LayoutTest(unittest.TestCase):
    def fixture(self, root):
        root.mkdir()
        for name in (*REQUIRED, *OPTIONAL):
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
        return (*REQUIRED, *OPTIONAL)

    def test_exact_relocation_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, target = root / "sealed", root / "workspace"
            present = self.fixture(source)
            before = {name: digest(source / name) for name in present}
            mapping = fixture_layout(source, target, present)
            self.assertEqual(mapping["Cognitive/index.db"], "cognitive-index.db")
            self.assertEqual(mapping["r2_memory.db"], "R2/r2_memory.db")
            self.assertEqual(mapping[".r2-cognitive-set-v1"], "R2/.r2-cognitive-set-v1")
            self.assertEqual(mapping[OPTIONAL[1]], OPTIONAL[1])
            self.assertEqual({name: digest(target / path) for name, path in mapping.items()}, before)
            self.assertEqual({name: digest(source / name) for name in present}, before)
            with self.assertRaises(FileExistsError):
                fixture_layout(source, target, present)

    def test_reject_partial_unknown_and_symlink_inventory(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, target = root / "sealed", root / "workspace"
            present = self.fixture(source)
            for bad in (present[1:], (*present, "../extra"), (*present, present[0])):
                with self.assertRaises(ValueError):
                    fixture_layout(source, target, bad)
                self.assertFalse(target.exists())
            (source / REQUIRED[0]).unlink()
            (source / REQUIRED[0]).symlink_to(source / REQUIRED[1])
            with self.assertRaisesRegex(ValueError, "symlink"):
                fixture_layout(source, target, present)
            self.assertFalse(target.exists())

    def test_failed_copy_leaves_original_and_no_partial_workspace(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, target = root / "sealed", root / "workspace"
            present = self.fixture(source)
            with patch("shutil.copyfileobj", side_effect=OSError("injected copy failure")):
                with self.assertRaisesRegex(OSError, "copy failure"):
                    fixture_layout(source, target, present)
            self.assertFalse(target.exists())
            self.assertTrue(all((source / name).read_bytes() == name.encode() for name in present))


if __name__ == "__main__":
    unittest.main()
