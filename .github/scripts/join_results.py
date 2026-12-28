#!/usr/bin/env python3
import json
import sys
from pathlib import Path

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
    root, wanted = Path(sys.argv[1]), {}
    # A part named SYSTEM:PART is one that only the hosts of that system have.
    for argument in sys.argv[2:]:
        system, _, part = argument.rpartition(":")
        wanted[part] = system
    names = {path.name for path in root.glob("results-*") if path.is_dir()}
    hosts = {name.removesuffix(next((f"-{part}" for part in wanted if name.endswith(f"-{part}")), "")) for name in names}
    lost = False
    for name in sorted(hosts):
        (root / name).mkdir(exist_ok=True)
        for part in ("", *(f"-{part}" for part, system in wanted.items() if name.endswith(system))):
            if name + part not in names:
                print(f"join-results: there is no {name}{part}", file=sys.stderr)
                lost = True
            elif part:
                join(root / name, root / (name + part))
                for path in sorted((root / (name + part)).rglob("*"), reverse=True):
                    path.rmdir()
                (root / (name + part)).rmdir()
    if lost:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
