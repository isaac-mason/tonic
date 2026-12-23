#!/usr/bin/env python3
import json
import sys
from pathlib import Path

PART = "-features"


def join(host, part):
    for source in sorted(part.rglob("*")):
        if source.is_dir():
            continue
        target = host / source.relative_to(part)
        if target.name == "durations.json" and target.exists():
            target = target.with_name("durations-features.json")
        elif target.name == "failure-stage" and target.exists():
            source.write_text(target.read_text() + source.read_text())
        elif target.exists() and target.read_bytes() != source.read_bytes():
            raise SystemExit(f"join-results: {host.name} and {part.name} have different {source.relative_to(part)}")
        target.parent.mkdir(parents=True, exist_ok=True)
        source.replace(target)


def main():
    root = Path(sys.argv[1])
    names = {path.name for path in root.glob("results-*") if path.is_dir()}
    hosts = {name.removesuffix(PART) for name in names}
    for name in sorted(hosts):
        for wanted in (name, name + PART):
            if wanted not in names:
                print(f"join-results: there is no {wanted}", file=sys.stderr)
        if name + PART in names:
            (root / name).mkdir(exist_ok=True)
            join(root / name, root / (name + PART))
            for path in sorted((root / (name + PART)).rglob("*"), reverse=True):
                path.rmdir()
            (root / (name + PART)).rmdir()
    if names != hosts | {name + PART for name in hosts}:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
