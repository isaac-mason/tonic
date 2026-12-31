#!/usr/bin/env python3
import sys
from pathlib import Path

from provenance import BUILDERS, ROOT, TEST_HOST, parts_in


def parts_of(host):
    return [part for part in parts_in((ROOT / TEST_HOST).read_text(encoding="utf-8"), host) if part != "test"]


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
    root, given = Path(sys.argv[1]), sys.argv[2:]
    wanted = given or sorted({part for host in BUILDERS for part in parts_of(host)})
    names = {path.name for path in root.glob("results-*") if path.is_dir()}
    hosts = {name.removesuffix(next((f"-{part}" for part in wanted if name.endswith(f"-{part}")), "")) for name in names}
    lost = False
    for name in sorted(hosts):
        (root / name).mkdir(exist_ok=True)
        for part in ("", *(f"-{part}" for part in (given or parts_of(name.removeprefix("results-"))))):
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
