#!/usr/bin/env python3
import json
import sys
from pathlib import Path

PARTS = ("features", "pieces")


def join(host, part):
    for source in sorted(part.rglob("*")):
        if source.is_dir():
            continue
        target = host / source.relative_to(part)
        if target.name == "durations.json" and target.exists():
            target = target.with_name(f"durations-{part.name.rpartition('-')[2]}.json")
        elif target.name == "failure-stage" and target.exists():
            source.write_text(target.read_text() + source.read_text())
        elif target.exists() and target.read_bytes() != source.read_bytes():
            raise SystemExit(f"join-results: {host.name} and {part.name} have different {source.relative_to(part)}")
        target.parent.mkdir(parents=True, exist_ok=True)
        source.replace(target)


def main():
    root = Path(sys.argv[1])
    names = {path.name for path in root.glob("results-*") if path.is_dir()}
    found = {name: next((part for part in PARTS if name.endswith(f"-{part}")), None) for name in names}
    hosts = {name.removesuffix(f"-{part}") for name, part in found.items()}
    wanted = {part for part in found.values() if part} | {"features"}
    lost = False
    for name in sorted(hosts):
        parts = [f"{name}-{part}" for part in PARTS if part in wanted]
        for part in [name, *parts]:
            if part not in names:
                print(f"join-results: there is no {part}", file=sys.stderr)
                lost = True
        (root / name).mkdir(exist_ok=True)
        for part in parts:
            if part not in names:
                continue
            join(root / name, root / part)
            for path in sorted((root / part).rglob("*"), reverse=True):
                path.rmdir()
            (root / part).rmdir()
    if lost:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
