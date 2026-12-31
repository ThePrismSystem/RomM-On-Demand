"""python3 -I ci/check_exports.py <shared library>

Fails when the library exports a symbol whose name doesn't start with romm_.
"""
import subprocess
import sys

DEFINED = set("TtDdBbRrWVi")


def bad_symbols(nm_output: str) -> list[str]:
    bad = []
    for line in nm_output.splitlines():
        parts = line.split()
        if len(parts) < 3 or parts[-2] not in DEFINED:
            continue
        if not parts[-1].startswith("romm_"):
            bad.append(parts[-1])
    return bad


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    output = subprocess.run(["nm", "-D", "--defined-only", argv[1]], check=True,
                            capture_output=True, text=True).stdout
    bad = bad_symbols(output)
    for name in bad:
        print(f"exported symbol without the romm_ prefix: {name}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
