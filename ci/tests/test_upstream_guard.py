import subprocess
import sys
import unittest
from pathlib import Path

CI = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CI))

from upstream_guard import NOREPLY, check_branch  # noqa: E402


class CheckBranch(unittest.TestCase):
    def test_branch_on_fork_main_passes(self):
        self.assertEqual(check_branch(["android/kit/a.kt"], ["someone@example.com"], True), [])

    def test_upstream_branch_with_android_fails(self):
        problems = check_branch(["src/a.cpp", "android/native/b.cpp"], [NOREPLY], False)
        self.assertEqual(len(problems), 1)
        self.assertIn("android/native/b.cpp", problems[0])

    def test_upstream_branch_with_listed_fork_file_fails(self):
        problems = check_branch(["tests/e2e/test_e2e_fork.cpp"], [NOREPLY], False,
                                fork_only=["tests/e2e/test_e2e_fork.cpp"])
        self.assertEqual(len(problems), 1)

    def test_private_address_fails(self):
        problems = check_branch(["src/a.cpp"], [NOREPLY, "me@example.com"], False)
        self.assertEqual(len(problems), 1)
        self.assertIn("me@example.com", problems[0])

    def test_clean_upstream_branch_passes(self):
        self.assertEqual(check_branch(["src/a.cpp", "tests/test_a.cpp"], [NOREPLY], False), [])

    def test_branch_on_fork_main_fails_when_meant_for_upstream(self):
        problems = check_branch(["src/a.cpp"], [NOREPLY], True, upstream_bound=True)
        self.assertEqual(len(problems), 1)
        self.assertIn("fork main", problems[0])

    def test_missing_branch_is_a_clear_error(self):
        result = subprocess.run(
            [sys.executable, "-I", str(CI / "upstream_guard.py"), "no/such/branch-for-the-guard",
             "--upstream", "HEAD", "--fork-main", "HEAD"],
            capture_output=True, text=True, cwd=CI.parent)
        self.assertEqual(result.returncode, 2)
        self.assertIn("no such branch", result.stderr)


if __name__ == "__main__":
    unittest.main()
