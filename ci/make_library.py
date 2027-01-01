"""python3 -I ci/make_library.py <library-dir> <manifest.json>

Writes a small RomM library of random bytes for the end-to-end tests and a manifest of every
file. The layout is RomM's: roms/<platform>/<game> and bios/<platform>/<file>. A folder under
roms/<platform>/ is one game; its update/, dlc/, hack/ and demo/ subfolders are RomM's category
folders. The same seed always gives the same bytes.
"""
import hashlib
import json
import random
import sys
from pathlib import Path

KIB = 1024
MIB = 1024 * KIB

# (path, game, platform, kind, size). game is the game folder or file name; firmware has none.
LAYOUT = [
    ("roms/ngc/Streaming Test (USA).iso", "Streaming Test (USA).iso", "ngc", "game", 5 * MIB + 3),
    ("roms/ngc/Category Test/Category Test.iso", "Category Test", "ngc", "game", 48 * KIB),
    ("roms/ngc/Category Test/update/Category Test v1.1.bin", "Category Test", "ngc", "update", 3 * KIB),
    ("roms/ngc/Category Test/dlc/Category Test Extra.bin", "Category Test", "ngc", "dlc", 5 * KIB),
    ("roms/ngc/Category Test/hack/Category Test Hack.bin", "Category Test", "ngc", "hack", 7 * KIB),
    ("roms/ngc/Category Test/demo/Category Test Demo.bin", "Category Test", "ngc", "demo", 2 * KIB),
    ("roms/psx/Three Files/Three Files.cue", "Three Files", "psx", "game", 211),
    ("roms/psx/Three Files/Three Files (Track 1).bin", "Three Files", "psx", "game", 40 * KIB + 1),
    ("roms/psx/Three Files/Three Files (Track 2).bin", "Three Files", "psx", "game", 24 * KIB),
    ("roms/psx/Small Test.bin", "Small Test.bin", "psx", "game", 16 * KIB),
    ("bios/psx/test-bios.bin", None, "psx", "firmware", 4 * KIB),
]


def build(root: Path, seed: int = 1) -> list:
    rng = random.Random(seed)
    files = []
    for path, game, platform, kind, size in LAYOUT:
        data = rng.randbytes(size)
        target = Path(root) / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        files.append({"path": path, "game": game, "platform": platform, "kind": kind,
                      "size": size, "sha1": hashlib.sha1(data).hexdigest()})
    return files


def main(argv: list) -> int:
    if len(argv) != 3:
        print(__doc__.strip().splitlines()[0], file=sys.stderr)
        return 2
    files = build(Path(argv[1]))
    games = {(f["platform"], f["game"]) for f in files if f["game"] is not None}
    Path(argv[2]).write_text(json.dumps({"games": len(games), "files": files}, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
