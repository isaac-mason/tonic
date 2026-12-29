#!/usr/bin/env python3
"""Compare the Android link libraries to every ABI and API in the pinned sysroot."""

import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "targets"))
import elf_file


def exports(file):
    return {(s.name, info >> 4, info & 15, s.version, s.hidden) for s, info in file.symbol_info() if s.defined}


def check(tonic, reference):
    for target in ("aarch64-linux-android", "x86_64-linux-android"):
        levels = sorted(int(p.name) for p in (reference / target).iterdir())
        if levels != list(range(29, 38)):
            raise SystemExit(f"{target}: expected Android API levels 29–37, found {levels}")
        for level in levels:
            name = f"{target}.{level}"
            expected = reference / target / str(level)
            path = subprocess.check_output([tonic, "cc", "-target", name, "-print-file-name=libc.so"], text=True).strip()
            actual = Path(path).parent
            files = sorted(p.name for p in expected.glob("*.so"))
            if not files or not Path(path).is_file() or sorted(p.name for p in actual.glob("*.so")) != files:
                raise SystemExit(f"{name}: Android library inventory differs from {files}")
            count = 0
            for file in files:
                ref = elf_file.read(expected / file)
                own = elf_file.read(actual / file)
                if (ref.machine, ref.soname, ref.version_names()) != (own.machine, own.soname, own.version_names()):
                    raise SystemExit(f"{name} {file}: machine, SONAME or version definitions differ")
                wanted, found = exports(ref), exports(own)
                if found != wanted:
                    raise SystemExit(f"{name} {file}: missing {wanted - found}, extra {found - wanted}")
                count += len(found)
            print(f"{name}: {len(files)} libraries, {count} exports", flush=True)


if __name__ == "__main__":
    check(sys.argv[1], Path(sys.argv[2]))
