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



class MainRef(unittest.TestCase):
    def test_merge_base_uses_the_given_main(self):
        import os
        import subprocess
        import tempfile
        script = Path(__file__).resolve().parents[1] / "changed_base.py"
        with tempfile.TemporaryDirectory() as tmp:
            def git(*args):
                return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.com", *args],
                                      cwd=tmp, check=True, capture_output=True, text=True).stdout.strip()
            git("init", "-q", "-b", "main")
            git("commit", "-q", "--allow-empty", "-m", "one")
            first = git("rev-parse", "HEAD")
            git("branch", "upstream-main")
            git("commit", "-q", "--allow-empty", "-m", "two")
            git("update-ref", "refs/remotes/origin/main", "HEAD")
            git("checkout", "-q", "-b", "work")
            git("commit", "-q", "--allow-empty", "-m", "three")
            env = {k: v for k, v in os.environ.items() if not k.startswith("GITHUB_")}
            env.update(GITHUB_EVENT_NAME="workflow_dispatch", CHANGED_BASE_MAIN="upstream-main")
            out = subprocess.run([sys.executable, "-I", str(script)], cwd=tmp, env=env,
                                 check=True, capture_output=True, text=True).stdout.strip()
            self.assertEqual(out, first)


if __name__ == "__main__":
    unittest.main()
