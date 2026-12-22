#!/bin/sh
set -eu

here=$(cd "$(dirname "$0")" && pwd)
stage1=$(cd "$1" && pwd)
binaries=$stage1/tonic-build/test-bin
failed=

run() {
    name=$1
    shift
    echo "== $name"
    "$@" || failed="$failed $name"
}

run cache.py python3 -B "$here/cache.py" "$binaries/cache-test"
run "pieces.py with a fake compiler" python3 -B "$here/pieces.py" "$binaries/piece-runner"
run pieces.py python3 -B "$here/pieces.py" "$binaries/piece-runner" --tonic "$stage1/out/tonic"
run cache-environment.sh "$here/cache-environment.sh" "$stage1/out/tonic" "$stage1/out/lib"
run cache-link-inputs.sh "$here/cache-link-inputs.sh" "$stage1/out/tonic" "$stage1/out/lib"
if [ -n "$failed" ]; then
    echo "pieces-all: failed:$failed" >&2
    exit 1
fi
