#!/usr/bin/env python3

import ctypes
import pathlib
import re
import sys

library_path = pathlib.Path(sys.argv[1]).resolve()
expected_version = sys.argv[2]
baseline_header = pathlib.Path(sys.argv[3])

if not library_path.is_file():
    raise SystemExit(f"Missing library: {library_path}")

library = ctypes.CDLL(str(library_path))

library.romm_abi_version.argtypes = []
library.romm_abi_version.restype = ctypes.c_uint32

library.romm_version_string.argtypes = []
library.romm_version_string.restype = ctypes.c_char_p

abi = library.romm_abi_version()
version = library.romm_version_string().decode("ascii")

if abi != 1:
    raise SystemExit(f"Incompatible engine ABI: {abi}")

if version != expected_version:
    raise SystemExit(
        f"Expected engine {expected_version}, received {version}"
    )

header = baseline_header.read_text(encoding="utf-8")

symbols = sorted(set(re.findall(
    r"\b(romm_[a-zA-Z0-9_]+)\s*\(",
    header
)))

if not symbols:
    raise SystemExit("No baseline API symbols discovered")

missing = [
    symbol for symbol in symbols
    if not hasattr(library, symbol)
]

if missing:
    raise SystemExit(
        "Missing baseline API symbols: " + ", ".join(missing)
    )

print(f"PASS: Engine version {version}")
print(f"PASS: Engine ABI {abi}")
print(f"PASS: All {len(symbols)} baseline API symbols available")
print("PASS: Native shared library loaded successfully")
