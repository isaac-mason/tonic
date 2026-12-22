import pathlib
import re
import sys


def answers(path):
    text = pathlib.Path(path).read_text()
    found = {}
    for word, name in re.findall(r"^\s*(?:/\*\s*)?#\s*(define|undef)\s+(HAVE_\w+)", text, re.MULTILINE):
        value = re.search(rf"^\s*#\s*define\s+{name}[ \t]*(\S*)", text, re.MULTILINE)
        found[name] = value[1] if value else None
    return found


autotools, cmake = (answers(path) for path in sys.argv[1:])
shared = sorted(autotools.keys() & cmake.keys())
if len(shared) < 100:
    sys.exit(f"compare-config: only {len(shared)} checks in both files")
different = [name for name in shared if autotools[name] != cmake[name]]
for name in different:
    print(f"compare-config: {name}: autotools {autotools[name]}, cmake {cmake[name]}")
sys.exit(bool(different))
