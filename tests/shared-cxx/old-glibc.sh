#!/bin/sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
target=x86_64-linux-gnu.2.17
"$here/../shared-cxx.sh" "$1" "$2" "$3" "$target"
directory=$(cd "$3/$target" && pwd)
readelf -V "$directory/libc++_shared.so" > "$directory/versions"
grep 'Name: GLIBC_' "$directory/versions"
python3 -B - "$directory/versions" <<'PY'
import pathlib
import re
import sys

names = re.findall(r'Name: GLIBC_(\S+)', pathlib.Path(sys.argv[1]).read_text())
if not names or any(tuple(map(int, name.split('.'))) > (2, 17) for name in names):
    raise SystemExit(f'unexpected glibc requirement: {names}')
PY
docker run --rm -v "$here/..:/tests:ro" -v "$directory:/sample" quay.io/pypa/manylinux2014_x86_64 \
    sh -ec 'version=$(getconf GNU_LIBC_VERSION); echo "$version"; test "$version" = "glibc 2.17"; /tests/shared-cxx/run.sh /sample x86_64-linux-gnu.2.17'
