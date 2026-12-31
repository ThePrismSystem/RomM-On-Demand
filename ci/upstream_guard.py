"""python3 -I ci/upstream_guard.py <branch> --upstream <upstream main> --fork-main <fork main>

Checks a branch meant for joonboi/RomM-On-Demand before it goes there: it must not touch the
fork-only files (android/ is GPL-2.0-or-later, upstream is MIT) and every commit must use the
GitHub noreply address. A branch that contains fork main isn't meant for upstream and passes.
Run it before pushing a branch for upstream; the engine workflow runs it on a manual check.
"""
import argparse
import subprocess
import sys
from pathlib import Path

NOREPLY = "10910959+ThePrismSystem@users.noreply.github.com"
FORK_ONLY = ["android/", "ci/kit-host/", "ci/kit-host-agp8/", ".github/workflows/fork.yml"]
FORK_ONLY_LIST = Path(__file__).resolve().parent / "fork-only.txt"


def check_branch(changed_paths, commit_emails, based_on_fork_main, fork_only=()):
    if based_on_fork_main:
        return []
    problems = []
    prefixes = FORK_ONLY + list(fork_only)
    for path in changed_paths:
        if any(path == p or (p.endswith("/") and path.startswith(p)) for p in prefixes):
            problems.append(f"fork-only file in a branch for upstream: {path}")
    for email in sorted(set(commit_emails) - {NOREPLY}):
        problems.append(f"commit address that isn't the GitHub noreply one: {email}")
    return problems


def git(*args):
    return subprocess.run(["git", *args], check=True, capture_output=True, text=True).stdout


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("branch")
    parser.add_argument("--upstream", required=True)
    parser.add_argument("--fork-main", required=True)
    args = parser.parse_args(argv[1:])
    for name in (args.branch, args.upstream, args.fork_main):
        if subprocess.run(["git", "rev-parse", "--verify", "--quiet", f"{name}^{{commit}}"],
                          capture_output=True).returncode != 0:
            print(f"no such branch or commit: {name}", file=sys.stderr)
            return 2
    on_fork_main = subprocess.run(["git", "merge-base", "--is-ancestor", args.fork_main, args.branch],
                                  capture_output=True).returncode == 0
    changed = git("diff", "--name-only", f"{args.upstream}...{args.branch}").split()
    emails = git("log", "--format=%ae%n%ce", f"{args.upstream}..{args.branch}").split()
    listed = []
    if FORK_ONLY_LIST.exists():
        listed = [line.strip() for line in FORK_ONLY_LIST.read_text().splitlines()
                  if line.strip() and not line.startswith("#")]
    problems = check_branch(changed, emails, on_fork_main, listed)
    for problem in problems:
        print(problem)
    if not problems:
        print("OK: nothing fork-only, every commit uses the noreply address"
              if not on_fork_main else "OK: the branch is based on fork main, so it isn't for upstream")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
