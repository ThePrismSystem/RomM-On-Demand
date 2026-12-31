"""python3 -I ci/coverage_floor.py <gcovr JSON summary> [--floor FILE] [--no-floor] [--summary-out FILE]

Prints the coverage of each file, worst first, and fails when the total for lines or branches is
below the floor in ci/coverage-floor.txt.
"""
import argparse
import json
import sys
from pathlib import Path

FLOOR = Path(__file__).resolve().parent / "coverage-floor.txt"
KEYS = {"lines": "line_percent", "branches": "branch_percent"}


def read_floor(path) -> dict:
    floor = {}
    for line in Path(path).read_text().splitlines():
        if line.strip():
            name, value = line.split()
            floor[name] = float(value)
    if set(floor) != set(KEYS):
        raise ValueError(f"{path} needs exactly these values: {', '.join(KEYS)}")
    return floor


def failures(summary: dict, floor: dict) -> list:
    result = []
    for name, key in KEYS.items():
        if summary.get(key) is None:
            raise ValueError(f"the coverage summary has no {key}")
        if summary[key] < floor[name]:
            result.append(f"{name}: {summary[key]:.1f}% is below the floor of {floor[name]:.0f}%")
    return result


def table(summary: dict) -> str:
    rows = ["| File | Lines | Branches |", "|---|---|---|"]
    files = sorted(summary.get("files", []), key=lambda f: (f.get("line_percent") or 0.0))
    for f in files:
        rows.append(f"| {f['filename']} | {f.get('line_percent') or 0:.1f}% of {f.get('line_total', 0)} "
                    f"| {f.get('branch_percent') or 0:.1f}% of {f.get('branch_total', 0)} |")
    rows.append(f"| **Total** | {summary.get('line_percent') or 0:.1f}% | {summary.get('branch_percent') or 0:.1f}% |")
    return "\n".join(rows)


def main(argv: list) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("summary")
    parser.add_argument("--floor", default=str(FLOOR))
    parser.add_argument("--no-floor", action="store_true", help="only print the table")
    parser.add_argument("--summary-out")
    args = parser.parse_args(argv[1:])
    summary = json.loads(Path(args.summary).read_text())
    text = table(summary)
    print(text)
    if args.summary_out:
        with open(args.summary_out, "a", encoding="utf-8") as out:
            out.write("## Coverage\n\n" + text + "\n")
    if args.no_floor:
        return 0
    problems = failures(summary, read_floor(args.floor))
    for problem in problems:
        print(problem, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
