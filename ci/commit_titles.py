"""python3 -I ci/commit_titles.py <base>..<head> [--title "PR title"]

Fails when the PR title or a commit subject isn't a Conventional Commits title of at most 72
characters. Merge commits are skipped.
"""
import argparse
import re
import subprocess
import sys

TYPES = "feat|fix|refactor|docs|test|chore|style|perf|ci|build"
TITLE = re.compile(rf"^({TYPES})(\([a-z0-9._/-]+\))?!?: \S.*$")


def ok_title(title):
    return len(title) <= 72 and bool(TITLE.match(title))


def subjects_to_check(subjects):
    return [s for s in subjects if not s.startswith("Merge ")]


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("range")
    parser.add_argument("--title")
    args = parser.parse_args(argv[1:])
    subjects = subprocess.run(["git", "log", "--format=%s", args.range], check=True,
                              capture_output=True, text=True).stdout.splitlines()
    checked = ([("PR title", args.title)] if args.title is not None else []) + \
        [("commit", s) for s in subjects_to_check(subjects)]
    bad = [(kind, text) for kind, text in checked if not ok_title(text)]
    for kind, text in bad:
        print(f"{kind} isn't a Conventional Commits title of at most 72 characters: {text}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
