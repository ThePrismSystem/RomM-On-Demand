import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from changed_base import base_for  # noqa: E402

PR_BASE = "1" * 40
BEFORE = "2" * 40
MERGE_BASE = "3" * 40
NEW_BRANCH = "0" * 40


class BaseFor(unittest.TestCase):
    def test_pull_request_uses_pr_base(self):
        self.assertEqual(base_for("pull_request", PR_BASE, None, MERGE_BASE), PR_BASE)

    def test_push_uses_before_sha(self):
        self.assertEqual(base_for("push", None, BEFORE, MERGE_BASE), BEFORE)

    def test_new_branch_push_falls_back_to_merge_base(self):
        self.assertEqual(base_for("push", None, NEW_BRANCH, MERGE_BASE), MERGE_BASE)

    def test_force_push_with_unknown_before_falls_back(self):
        self.assertEqual(base_for("push", None, None, MERGE_BASE), MERGE_BASE)

    def test_other_events_use_merge_base(self):
        self.assertEqual(base_for("workflow_dispatch", None, None, MERGE_BASE), MERGE_BASE)


if __name__ == "__main__":
    unittest.main()
