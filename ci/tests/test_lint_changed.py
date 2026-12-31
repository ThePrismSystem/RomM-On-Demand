import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / "ci" / "lint-changed.sh"
CLEAN = "int add(int a, int b) {\n    return a + b;\n}\n"
UNTOUCHED_BAD = "int   keep (  ) {return 1;}\n"


class LintChanged(unittest.TestCase):
    """Runs ci/lint-changed.sh in a scratch repository (formatting only; clang-tidy runs in CI)."""

    @classmethod
    def setUpClass(cls):
        for tool in ("clang-format", "clang-format-diff.py"):
            if shutil.which(tool) is None:
                raise RuntimeError(f"{tool} is not on PATH: put the bin folder of ci/python-tools.sh on PATH")

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self.tmp.name)
        self.git("init", "-q", "-b", "main")
        shutil.copy(REPO / ".clang-format", self.repo / ".clang-format")
        (self.repo / "src").mkdir()
        (self.repo / "src" / "old.cpp").write_text(UNTOUCHED_BAD + CLEAN)
        self.base = self.commit("base")

    def tearDown(self):
        self.tmp.cleanup()

    def git(self, *args):
        return subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.com", *args],
                              cwd=self.repo, check=True, capture_output=True, text=True).stdout.strip()

    def commit(self, message):
        self.git("add", "-A")
        self.git("commit", "-q", "-m", message)
        return self.git("rev-parse", "HEAD")

    def lint(self, base=None, env=None):
        full_env = dict(os.environ, LINT_SKIP_TIDY="1", **(env or {}))
        return subprocess.run(["bash", str(SCRIPT), base or self.base], cwd=self.repo, env=full_env,
                              capture_output=True, text=True)

    def test_badly_formatted_new_line_fails(self):
        (self.repo / "src" / "new.cpp").write_text("int   bad (  ) {return 2;}\n")
        self.commit("bad")
        result = self.lint()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("src/new.cpp", result.stdout)

    def test_clean_change_passes_and_untouched_lines_are_ignored(self):
        path = self.repo / "src" / "old.cpp"
        path.write_text(path.read_text() + "int sub(int a, int b) {\n    return a - b;\n}\n")
        self.commit("clean")
        result = self.lint()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_pure_rename_checks_nothing(self):
        self.git("mv", "src/old.cpp", "src/moved.cpp")
        self.commit("rename")
        result = self.lint()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_invalid_style_file_is_an_error(self):
        (self.repo / ".clang-format").write_text("BasedOnStyle: [\n")
        (self.repo / "src" / "new.cpp").write_text(CLEAN)
        self.commit("bad style")
        result = self.lint()
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)

    def test_missing_clang_format_is_an_error(self):
        (self.repo / "src" / "new.cpp").write_text(CLEAN)
        self.commit("new")
        result = self.lint(env={"CLANG_FORMAT": "/nonexistent/clang-format"})
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)

    def test_unknown_base_is_an_error(self):
        result = self.lint(base="0123456789abcdef0123456789abcdef01234567")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)

    def test_no_code_changes_passes(self):
        (self.repo / "notes.txt").write_text("text\n")
        self.commit("text")
        result = self.lint()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
