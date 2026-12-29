#!/usr/bin/env python3
import os
import re
import sys
from pathlib import Path

HOSTS = [f"{arch}-{system}" for system in ("linux", "macos", "windows") for arch in ("x86_64", "aarch64")]
SYSTEMS = ("linux-android", "linux-musl", "linux-gnu", "linux-gnu.old", "macos", "macos.11.0", "windows-gnu")
IOS = ("aarch64-ios", "aarch64-ios-simulator")
TARGETS = [f"{arch}-{system}" for system in SYSTEMS for arch in ("x86_64", "aarch64")] + [*IOS, "wasm32-freestanding", "wasm64-freestanding"]
OLDEST = {"x86_64-linux-gnu.2.28": "x86_64-linux-gnu.old", "aarch64-linux-gnu.2.38": "aarch64-linux-gnu.old"}
STATUS = {"passed": "ran", "built": "built", "compiled": "built", "refused": "refused", "rejected": "refused", "not": "skipped"}
EMPTY = "not tested"
LIMIT = "documented limit"


def features():
    for line in (Path(__file__).parent / "features.txt").read_text(encoding="utf-8").splitlines():
        if line.strip() and not line.startswith("#"):
            fields = [field.strip() for field in line.split("|")]
            yield fields + [""] * (6 - len(fields))


def expand(names):
    result = set()
    for name in names.split():
        if name == "wasm":
            result.update(target for target in TARGETS if target.startswith("wasm"))
        else:
            result.update(target for target in TARGETS if name in (target, target.split("-", 1)[1]))
    return result


def phone(target):
    return target in IOS or target.endswith("-linux-android")


def runs(host, target):
    return target.startswith("wasm") or (not phone(target) and target.startswith(host))


def read(directory, results, pattern):
    if results == LIMIT:
        return dict.fromkeys(TARGETS, (LIMIT, ""))
    path = directory / results
    if not path.is_file():
        return {}
    before, after = pattern.split("*")
    row = re.compile(re.escape(before) + r"(\S+)" + re.escape(after) + r" (\S+)(.*)")
    found = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        match = row.fullmatch(line.strip())
        if match:
            target = OLDEST.get(match[1], match[1])
            word = "refused" if match[2] == "failed(refused)" else match[2]
            found[target] = (STATUS.get(word, "failed"), match[2] + match[3])
    return found


def main():
    root = Path(sys.argv[1])
    strict = "--strict" in sys.argv[2:]
    problems = []
    cells = {}
    present = [host for host in HOSTS if (root / f"results-{host}").is_dir()]
    if not present:
        raise SystemExit(f"coverage: no results-<host> in {root}")
    rows = list(features())
    for host in present:
        for name, results, pattern, required, refused, without in rows:
            found = read(root / f"results-{host}", results, pattern)
            required, refused = expand(required), expand(refused)
            for target in TARGETS:
                status, detail = found.get(target, (EMPTY, ""))
                cells[host, target, name] = status
                where = f"{host}: {name} for {target}: {status}"
                if status == "failed":
                    problems.append(f"{where}: {detail}")
                elif status == "refused" and target not in refused:
                    problems.append(f"{where}, and tests/features.txt does not say so")
                elif status in ("ran", "built") and target in refused:
                    problems.append(f"{where}, and tests/features.txt says it is refused")
                elif target in required and phone(target) and status not in ("ran", "built"):
                    problems.append(f"{where}, and every host must build it")
                elif target in required and runs(host, target) and status != "ran" and without != host.split("-")[1]:
                    problems.append(f"{where}, and its own host must run it")

    print("# What has run\n")
    print("Android and iOS cells cover all selected hosts. Other cells show the target's own host. `ran`: built and run there. `built`: built, and nothing ran it.")
    print("`refused`: tonic says it is not supported. `not tested`: no test said anything.")
    print("`documented limit`: README.md says tonic does not support it reliably.\n")
    wanted = os.environ.get("ONLY_HOSTS", "").split() or HOSTS
    if set(wanted) - set(HOSTS):
        raise SystemExit(f"coverage: unknown hosts in {wanted}")
    if wanted is not HOSTS:
        print(f"**Partial: only {', '.join(wanted)}. This is not a full test.**\n")
    absent = [host for host in wanted if host not in present]
    if absent:
        print(f"No results from {', '.join(absent)}: every cell of theirs is not tested.\n")
    print("| | " + " | ".join(TARGETS) + " |\n|---|" + "---|" * len(TARGETS))
    order = ("failed", EMPTY, "skipped", "built", LIMIT, "refused", "ran")
    for name, *_ in rows:
        line = []
        for target in TARGETS:
            hosts = wanted if phone(target) else [host for host in HOSTS if runs(host, target)]
            natives = [cells.get((host, target, name), EMPTY) for host in hosts]
            line.append(min(natives, key=order.index))
        print(f"| {name} | " + " | ".join(line) + " |")
    print("\n## Each host\n\n| Host | " + " | ".join(reversed(order)) + " |\n|---|" + "---:|" * len(order))
    for host in HOSTS:
        statuses = [cells.get((host, target, name), EMPTY) for target in TARGETS for name, *_ in rows]
        print(f"| {host} | " + " | ".join(str(statuses.count(status)) for status in reversed(order)) + " |")
    if problems or absent:
        print("\n## Problems\n")
        for problem in [f"{host}: no results" for host in absent] + problems:
            print(f"- {problem}")
    if strict and (problems or absent):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
