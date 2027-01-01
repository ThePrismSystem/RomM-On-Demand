import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

CI = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CI))

from make_library import build  # noqa: E402

KIB = 1024
MIB = 1024 * KIB


class MakeLibrary(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_same_seed_gives_same_bytes(self):
        first = build(self.root / "a", seed=7)
        second = build(self.root / "b", seed=7)
        self.assertEqual([f["sha1"] for f in first], [f["sha1"] for f in second])
        other = build(self.root / "c", seed=8)
        self.assertNotEqual([f["sha1"] for f in first], [f["sha1"] for f in other])

    def test_manifest_hashes_match_files(self):
        files = build(self.root)
        for entry in files:
            data = (self.root / entry["path"]).read_bytes()
            self.assertEqual(len(data), entry["size"], entry["path"])
            self.assertEqual(hashlib.sha1(data).hexdigest(), entry["sha1"], entry["path"])

    def test_layout_has_every_kind(self):
        files = build(self.root)
        self.assertEqual({f["platform"] for f in files}, {"ngc", "psx"})
        self.assertEqual({f["kind"] for f in files},
                         {"game", "update", "dlc", "hack", "demo", "firmware"})
        by_game = {}
        for f in files:
            if f["game"] is not None:
                by_game.setdefault((f["platform"], f["game"]), []).append(f)
        with_categories = [g for g, fs in by_game.items()
                           if {"update", "dlc", "hack", "demo"} <= {f["kind"] for f in fs}]
        self.assertEqual(len(with_categories), 1)
        platform, game = with_categories[0]
        for kind in ("update", "dlc", "hack", "demo"):
            entries = [f for f in by_game[(platform, game)] if f["kind"] == kind]
            self.assertEqual(len(entries), 1, kind)
            self.assertTrue(entries[0]["path"].startswith(f"roms/{platform}/{game}/{kind}/"), entries[0]["path"])
        multi = [g for g, fs in by_game.items() if [f["kind"] for f in fs] == ["game"] * 3]
        self.assertEqual(len(multi), 1)
        firmware = [f for f in files if f["kind"] == "firmware"]
        self.assertTrue(firmware)
        for f in firmware:
            self.assertIsNone(f["game"])
            self.assertTrue(f["path"].startswith("bios/psx/"), f["path"])
        sizes = sorted(f["size"] for f in files)
        self.assertEqual(sizes[-1], 5 * MIB + 3)
        self.assertLess(sizes[-2], 64 * KIB)

    def test_total_size_under_8_mib(self):
        files = build(self.root)
        self.assertLess(sum(f["size"] for f in files), 8 * MIB)
        on_disk = sum(p.stat().st_size for p in self.root.rglob("*") if p.is_file())
        self.assertLess(on_disk, 8 * MIB)

    def test_cli_writes_the_manifest(self):
        manifest = self.root / "manifest.json"
        subprocess.run([sys.executable, "-I", str(CI / "make_library.py"), str(self.root / "lib"),
                        str(manifest)], check=True)
        data = json.loads(manifest.read_text())
        games = {(f["platform"], f["game"]) for f in data["files"] if f["game"] is not None}
        self.assertEqual(data["games"], len(games))
        self.assertTrue((self.root / "lib" / data["files"][0]["path"]).is_file())


if __name__ == "__main__":
    unittest.main()
