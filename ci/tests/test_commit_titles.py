import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from commit_titles import ok_title, subjects_to_check  # noqa: E402


class Titles(unittest.TestCase):
    def test_valid_titles(self):
        self.assertTrue(ok_title("ci: check every pull request"))
        self.assertTrue(ok_title("fix(catalog): keep stored firmware"))
        self.assertTrue(ok_title("feat(api)!: drop the old login"))

    def test_too_long(self):
        self.assertFalse(ok_title("docs: " + "a" * 67))
        self.assertTrue(ok_title("docs: " + "a" * 66))

    def test_unknown_type(self):
        self.assertFalse(ok_title("update: change things"))

    def test_missing_colon(self):
        self.assertFalse(ok_title("fix the catalog"))

    def test_merge_commits_are_skipped(self):
        self.assertEqual(subjects_to_check(["Merge pull request #3 from a/b", "ci: x"]), ["ci: x"])


if __name__ == "__main__":
    unittest.main()
