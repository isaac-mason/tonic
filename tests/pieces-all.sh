#!/bin/sh
set -eu

here=$(cd "$(dirname "$0")" && pwd)
stage1=$(cd "$1" && pwd)
failed=

run() {
    name=$1
    shift
    echo "== $name"
    "$@" || failed="$failed $name"
}

run cache-environment.sh "$here/cache-environment.sh" "$stage1/out/tonic" "$stage1/out/lib"
run cache-link-inputs.sh "$here/cache-link-inputs.sh" "$stage1/out/tonic" "$stage1/out/lib"
if [ -n "$failed" ]; then
    echo "pieces-all: failed:$failed" >&2
    exit 1
fi
