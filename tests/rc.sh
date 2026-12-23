#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
. "$root/tests/host.sh"
host=$host_arch-$host_os
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

if [ ! -d "$(dirname "$tonic")/lib" ] && [ -d "$(dirname "$tonic")/out/lib" ]; then
    ln "$tonic" "$work/tonic" 2>/dev/null || cp "$tonic" "$work/tonic"
    ln -s "$(cd "$(dirname "$tonic")/out/lib" && pwd)" "$work/lib"
    tonic="$work/tonic"
fi

"$tonic" rc --help > "$work/help"
grep -q '^Usage: tonic rc ' "$work/help" || {
    echo "rc: --help prints $(head -n 1 "$work/help")" >&2
    exit 1
}
"$tonic" c++ -target "$host" -std=c++17 -O1 -I"$root/src" \
    "$root"/src/rc/*.cpp "$root"/tests/rc/run.cpp "$root"/tests/rc/*_test.cpp -o "$work/rc_tests"
cd "$work"
./rc_tests
