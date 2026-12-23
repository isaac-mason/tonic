#!/usr/bin/env python3
import json
import sys
from pathlib import Path

TABLE = Path(__file__).resolve().parents[2] / "tests/faults/table.txt"


def takes(host, needs, named):
    system = host.split("-")[1]
    return needs in (host, system) or needs == "any" and (named or system == "linux")


def rows(host, names):
    found = []
    for line in TABLE.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        fault, needs, command, _ = (field.strip() for field in line.split("|", 3))
        if takes(host, needs, bool(names)) and (not names or fault in names):
            found.append((command, fault))
    missing = set(names) - {fault for _, fault in found}
    if missing:
        raise SystemExit(f"faults: no row for {host} is named {', '.join(sorted(missing))}")
    if not found:
        raise SystemExit(f"faults: no row for {host}")
    return found


def groups(found, size):
    result = []
    for command in sorted({command for command, _ in found}):
        faults = [fault for needs, fault in found if needs == command]
        result += [faults[start:start + size] for start in range(0, len(faults), size)]
    packed = []
    for group in sorted(result, key=len, reverse=True):
        room = next((other for other in packed if len(other) + len(group) <= size), None)
        if room is None:
            packed.append(list(group))
        else:
            room += group
    return [" ".join(group) for group in packed]


if __name__ == "__main__":
    print(json.dumps(groups(rows(sys.argv[1], sys.argv[3:]), int(sys.argv[2]))))
