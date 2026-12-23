#!/usr/bin/env python3
import re
import subprocess
import sys
from pathlib import Path

WARNING = re.compile(r"warning: (.*): function control flow change detected \(hash mismatch\) (\S+) Hash = \d+ up to (\d+) count discarded")


INTERNAL = re.compile(r"_ZL|_ZZL|_ZNL|_ZN(K?\d+\w*?)?12_GLOBAL__N_1")


def strong_symbols(nm, folders):
    files = sorted(path for folder in folders for path in Path(folder).rglob("*") if path.suffix in (".a", ".o"))
    if not files:
        raise SystemExit(f"stale-functions: no objects in {' '.join(folders)}")
    listed = subprocess.run([nm, "-m", "--defined-only", "--no-sort", "--quiet", *files], stdout=subprocess.PIPE, text=True, check=True).stdout
    return set(re.findall(r"\) (?:private )?external _(\S+)$", listed, re.M))


def is_inline(name, strong):
    return name.startswith("_Z") and not INTERNAL.match(name) and name not in strong


def main():
    target, log, *lookup = sys.argv[1:]
    stale = {}
    for file, name, count in WARNING.findall(Path(log).read_text(encoding="utf-8", errors="replace")):
        stale[file.replace("\\", "/"), name] = int(count)
    inline = set()
    if lookup:
        strong = strong_symbols(lookup[0], lookup[1:])
        inline = {key for key in stale if is_inline(key[1], strong)}
    llvm = {key for key in stale.keys() - inline if "/llvm-project/" in key[0]}
    own = stale.keys() - inline - llvm

    def total(keys):
        return f"{len(keys)} (up to {sum(stale[key] for key in keys):,} counts)"

    hidden = f"inline: {total(inline)}" if lookup else "inline: not reported by LLVM for this target"
    print(f"{target}: functions that the profile does not match: tonic: {total(own)}, LLVM: {total(llvm)}, {hidden}")
    for file, name in sorted(own | llvm):
        print(f"  {file.rpartition('/tonic/')[2]} {name}")


if __name__ == "__main__":
    main()
