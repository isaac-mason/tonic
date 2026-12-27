#!/usr/bin/env python3
import hashlib
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
KEPT = {"tests/cache.cpp", "tests/piece-runner.cpp", ".github/workflows/build.yml", ".github/workflows/machine.yml",
        ".github/workflows/machine-build.yml", ".github/workflows/stage1.yml"}
EXCLUDED = {"cmake/tonic.cmake", "package", "version", "update"}


def git(*arguments):
    return subprocess.run(["git", *arguments], cwd=ROOT, check=True, stdout=subprocess.PIPE).stdout


def is_input(path):
    if path in KEPT:
        return True
    return path not in EXCLUDED and not path.startswith(("tests/", ".github/"))


def inputs(commit):
    entries = {}
    for line in git("ls-tree", "-r", "-z", "--full-tree", commit).decode().split("\0"):
        if line:
            blob, path = line.split("\t", 1)
            if is_input(path):
                entries[path] = blob
    if not entries:
        raise SystemExit(f"stage1-inputs: {commit} has no inputs")
    return entries


def digest(commit):
    return hashlib.sha256("".join(f"{blob}\t{path}\0" for path, blob in sorted(inputs(commit).items()))
                          .encode()).hexdigest()


def isolate():
    if os.environ.get("GITHUB_ACTIONS") != "true":
        raise SystemExit("stage1-inputs: isolate removes files and runs only in CI")
    if git("status", "--porcelain", "--untracked-files=no"):
        raise SystemExit("stage1-inputs: the checkout has changes")
    for path in git("ls-files", "-z").decode().split("\0"):
        if path and not is_input(path):
            (ROOT / path).unlink()


if __name__ == "__main__":
    if sys.argv[1:] == ["isolate"]:
        isolate()
    elif len(sys.argv) == 3 and sys.argv[1] == "digest":
        print(digest(sys.argv[2]))
    else:
        raise SystemExit("usage: stage1_inputs.py digest <commit> | isolate")
