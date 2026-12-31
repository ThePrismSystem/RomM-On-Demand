"""python3 -I ci/changed_base.py

Prints the commit that a CI run compares against: the PR base on a pull request, the previous tip
on a push, and otherwise (a new branch, a force push to an unknown commit, a manual run) the merge
base of HEAD with origin/main, or with CHANGED_BASE_MAIN when it is set (a manual check of a branch
for upstream compares with upstream main). Reads GITHUB_EVENT_NAME and GITHUB_EVENT_PATH.
"""
import json
import os
import subprocess
import sys

NO_COMMIT = "0" * 40


def base_for(event, pr_base_sha, before_sha, merge_base):
    if event == "pull_request" and pr_base_sha:
        return pr_base_sha
    if event == "push" and before_sha and before_sha != NO_COMMIT:
        return before_sha
    return merge_base


def git(*args):
    return subprocess.run(["git", *args], check=True, capture_output=True, text=True).stdout.strip()


def known(sha):
    return subprocess.run(["git", "cat-file", "-e", f"{sha}^{{commit}}"], capture_output=True).returncode == 0


def main():
    event = os.environ.get("GITHUB_EVENT_NAME", "")
    payload = {}
    if os.environ.get("GITHUB_EVENT_PATH"):
        with open(os.environ["GITHUB_EVENT_PATH"], encoding="utf-8") as f:
            payload = json.load(f)
    pr_base = (payload.get("pull_request") or {}).get("base", {}).get("sha")
    before = payload.get("before")
    if before and before != NO_COMMIT and not known(before):
        before = None
    print(base_for(event, pr_base, before, git("merge-base", "HEAD", os.environ.get("CHANGED_BASE_MAIN") or "origin/main")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
