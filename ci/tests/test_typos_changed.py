import os
import subprocess
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "typos-changed.sh"


class TyposChanged(unittest.TestCase):
    def test_unknown_base_is_an_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(["git", "init", "-q"], cwd=tmp, check=True)
            result = subprocess.run(["bash", str(SCRIPT), "0123456789abcdef0123456789abcdef01234567"],
                                    cwd=tmp, capture_output=True, text=True, env=dict(os.environ))
            self.assertEqual(result.returncode, 2, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
