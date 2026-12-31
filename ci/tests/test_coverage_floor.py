import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from coverage_floor import failures, read_floor, table  # noqa: E402


def summary(lines=72.0, branches=52.0, files=None):
    data = {"line_percent": lines, "branch_percent": branches, "files": files or []}
    return data


class Floor(unittest.TestCase):
    def test_equal_to_floor_passes(self):
        self.assertEqual(failures(summary(72.0, 52.0), {"lines": 72, "branches": 52}), [])

    def test_below_floor_fails(self):
        result = failures(summary(71.9, 52.0), {"lines": 72, "branches": 52})
        self.assertEqual(len(result), 1)
        self.assertIn("lines", result[0])

    def test_missing_value_is_an_error(self):
        with self.assertRaises(ValueError):
            failures({"line_percent": 80.0, "files": []}, {"lines": 72, "branches": 52})

    def test_reads_floor_file(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "floor.txt"
            path.write_text("lines 72\nbranches 52\n")
            self.assertEqual(read_floor(path), {"lines": 72.0, "branches": 52.0})

    def test_floor_file_needs_both_values(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "floor.txt"
            path.write_text("lines 72\n")
            with self.assertRaises(ValueError):
                read_floor(path)

    def test_table_sorts_worst_file_first(self):
        files = [
            {"filename": "src/good.cpp", "line_percent": 95.0, "branch_percent": 80.0,
             "line_total": 10, "branch_total": 4},
            {"filename": "src/bad.cpp", "line_percent": 20.0, "branch_percent": 10.0,
             "line_total": 50, "branch_total": 8},
        ]
        rows = table(summary(files=files)).splitlines()
        body = [row for row in rows if row.startswith("| src/")]
        self.assertTrue(body[0].startswith("| src/bad.cpp"))
        self.assertTrue(body[1].startswith("| src/good.cpp"))


if __name__ == "__main__":
    unittest.main()
