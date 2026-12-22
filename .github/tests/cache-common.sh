#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/cache-common-test.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/tests" "$work/tools" "$work/llvm-project" "$work/install/lib"
cp "$root/tests/cache-common.sh" "$root/tests/host.sh" "$work/tests/"
echo tonic > "$work/install/tonic"
echo 'test -f "$2/../tonic" && echo staged' > "$work/tools/stage-pieces.sh"
for directory in "" "$work"; do
    if [ -n "$directory" ]; then export TMPDIR="$directory"; else unset TMPDIR; fi
    [ "$(sh "$work/tests/cache-common.sh" "$work/install/tonic" "$work/install/lib")" = staged ]
done
echo "cache-common tests: ok"
