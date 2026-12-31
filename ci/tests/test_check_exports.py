import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from check_exports import bad_symbols  # noqa: E402


class BadSymbols(unittest.TestCase):
    def test_accepts_only_romm_symbols(self):
        self.assertEqual(bad_symbols("0000 T romm_engine_create\n0000 T romm_version_string\n"), [])

    def test_reports_other_symbols(self):
        output = "0000 T romm_a\n0000 T _ZN4romm3fooEv\n0000 W curl_easy_init\n"
        self.assertEqual(bad_symbols(output), ["_ZN4romm3fooEv", "curl_easy_init"])

    def test_ignores_absolute_and_undefined(self):
        self.assertEqual(bad_symbols("0000 A _edata\n         U malloc\n"), [])


if __name__ == "__main__":
    unittest.main()
