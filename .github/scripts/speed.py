#!/usr/bin/env python3
import importlib.util
import json
import sys
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[2]
LIMIT = 1.03
NOTICE = 1.01
MEASURED = {"startup": 1600, "host": 1600, "sqlite": 40, "cxx": 20, "real": 10}


def positive(samples):
    return isinstance(samples, list) and all(type(sample) in (int, float) and sample > 0 for sample in samples)


def change(pair):
    sides = [[a + b for a, b in zip(pair[side][::2], pair[side][1::2])] for side in ("new", "old")]
    return median([new / old for new, old in zip(*sides)])


def faults(times):
    found = []
    for name, count in MEASURED.items():
        new, old = (times.get(name, {}).get(side) for side in ("new", "old"))
        if not positive(new) or not positive(old) or len(new) != count or len(old) != count:
            found.append(f"{name} was not measured {count} times on each side")
            continue
        ratio = change(times[name])
        if ratio > LIMIT:
            found.append(f"{name} is slower: {100 * (ratio - 1):+.1f}%")
    return found


def slower(times):
    changes = {name: change(times[name]) for name in MEASURED}
    return [f"{name} {100 * (ratio - 1):+.1f}%" for name, ratio in changes.items() if ratio > NOTICE]


def table(host, times):
    lines = [f"| {host} | old | new | change |", "| --- | ---: | ---: | ---: |"]
    for name in MEASURED:
        new, old = times[name]["new"], times[name]["old"]
        unit = "ms" if name in ("startup", "host") else "s"
        lines.append(f"| {name} | {median(old):.2f} {unit} | {median(new):.2f} {unit} | {100 * (change(times[name]) - 1):+.1f}% |")
    return "\n".join(lines)


def main():
    host = sys.argv[1]
    new_manifest, old_manifest, new, old, source, results = [Path(path).absolute() for path in sys.argv[2:]]
    spec = importlib.util.spec_from_file_location("bar_compile", ROOT / "tests/bar/compile.py")
    bar = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bar)
    drivers = bar.drivers

    def both(first, second, cxx):
        return {"tonic": drivers(first, first, cxx)["tonic"], "clang": drivers(second, second, cxx)["tonic"]}

    bar.drivers = both
    bar.TRIALS = MEASURED
    results.mkdir(parents=True, exist_ok=True)
    (results / "host").write_text(host)
    small = results / "small.c"
    small.write_text("#include <stdio.h>\nint main(void) { return puts(\"small\") < 0; }\n")
    times = {
        "startup": bar.measure_startup(new, old, MEASURED["startup"]),
        "host": bar.measure_startup(new, old, MEASURED["host"], ("cc", "-c", small, "-o", results / "small.o")),
    }
    corpora = bar.compile_corpus(new, old, source, results, None)
    times.update((name, corpora[name]["times"]) for name in corpora)
    times = {name: {"new": pair["tonic"], "old": pair["clang"]} for name, pair in times.items()}
    data = {"host": host, "times": times}
    for side, manifest in (("new", new_manifest), ("old", old_manifest)):
        built = json.loads(manifest.read_text(encoding="utf-8"))
        data[side] = {key: built[key] for key in ("id", "head_sha", "archive")}
    (results / f"speed-{host}.json").write_text(json.dumps(data, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(table(host, times))
    differ = sum("mismatch" in pair for name in corpora for pair in corpora[name]["hashes"].values())
    print(f"\n{differ} objects differ between the two builds.")
    found = faults(times)
    for name in [] if found else slower(times):
        print(f"::warning title={host} is slower::{name}")
    if found:
        sys.exit(f"speed: {host}: " + "; ".join(found))


if __name__ == "__main__":
    main()
