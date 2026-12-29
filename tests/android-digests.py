#!/usr/bin/env python3
"""Check the Android rows even if every host dropped the same program."""

import re
import sys
from pathlib import Path

REQUIRED = {(arch + "-linux-android", test): count
            for arch in ("aarch64", "x86_64")
            for test, count in (("hello", 1), ("threads", 1), ("debug", 1), ("library", 3))}


def read(path):
    rows = {}
    for line in path.read_text().splitlines():
        if "-linux-android" not in line:
            continue
        target, test, *hashes = line.split()
        key = (target, test)
        if key in rows or REQUIRED.get(key) != len(hashes) or not all(re.fullmatch("[0-9a-f]{64}", h) for h in hashes):
            raise SystemExit(f"{path}: bad or duplicate Android row {line}")
        rows[key] = hashes
    if REQUIRED.keys() - rows.keys():
        raise SystemExit(f"{path}: missing Android rows {sorted(REQUIRED.keys() - rows.keys())}")
    return rows


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit("usage: android-digests.py programs.txt ...")
    reference = read(Path(sys.argv[1]))
    for other in sys.argv[2:]:
        found = read(Path(other))
        for key in sorted(reference):
            if reference[key] != found[key]:
                raise SystemExit(f"{other}: {key} differs from {sys.argv[1]}")
    print(f"Android: {len(reference)} program rows on each of {len(sys.argv) - 1} hosts")
