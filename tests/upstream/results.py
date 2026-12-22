#!/usr/bin/env python3
import argparse
import json
import re
import sys
from pathlib import Path

FAILED = ("FAIL", "XPASS", "UNRESOLVED", "TIMEOUT")
LISTED = re.compile(r"^(excluded\.txt:\d+): (fails|differs): ")


def read(path):
    tests = json.loads(Path(path).read_text(encoding="utf-8"))["tests"]
    return {test["name"]: test for test in tests}


def listed(test):
    found = LISTED.match(test["output"]) if test["code"] == "XFAIL" else None
    return found.groups() if found else None


def select(tonic):
    return sorted(name for name, test in tonic.items() if test["code"] in FAILED or listed(test))


def report(tonic, clang):
    groups = {"clang passes": [], "clang fails too": [], "clang gives no answer": [], "wrong reason": [], "only clang runs it": []}
    for name, test in sorted(tonic.items()):
        reference = clang.get(name, {"code": "NONE"})["code"]
        entry = listed(test)
        if entry:
            place, kind = entry
            if (kind == "fails" and reference == "PASS") or (kind == "differs" and reference in FAILED):
                groups["wrong reason"].append(f"{name} ({place} says {kind}, clang: {reference})")
        elif test["code"] in FAILED:
            group = {"PASS": "clang passes", "XFAIL": "clang passes"}.get(
                reference, "clang fails too" if reference in FAILED else "clang gives no answer")
            groups[group].append(f"{name} ({test['code']}, clang: {reference})")
        elif test["code"] == "UNSUPPORTED" and not test["output"].startswith("excluded.txt:") and reference in ("PASS", *FAILED):
            groups["only clang runs it"].append(f"{name} (clang: {reference})")
    return groups


def main():
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(dest="command", required=True)
    command = commands.add_parser("select")
    command.add_argument("tonic")
    command.add_argument("output")
    command = commands.add_parser("report")
    command.add_argument("tonic")
    command.add_argument("clang", nargs="?")
    command.add_argument("--filtered", action="store_true")
    options = parser.parse_args()
    tonic = read(options.tonic)
    if options.command == "select":
        names = select(tonic)
        Path(options.output).write_text(json.dumps(names), encoding="utf-8")
        print(len(names))
        return 0
    if not tonic:
        print("no tests")
        return 0 if options.filtered else 1
    counts = {}
    for test in tonic.values():
        counts[test["code"]] = counts.get(test["code"], 0) + 1
    print(", ".join(f"{count} {code}" for code, count in sorted(counts.items())))
    groups = report(tonic, read(options.clang) if options.clang else {})
    for title, lines in groups.items():
        if lines:
            print(f"\n{title}: {len(lines)}")
            print("\n".join(f"  {line}" for line in lines))
    return 1 if any(groups.values()) else 0


if __name__ == "__main__":
    sys.exit(main())
