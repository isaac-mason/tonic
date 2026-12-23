#!/usr/bin/env bash
# Go reads a type's pointer from the file of a shared library, where lld leaves 0 beside a RELA relocation, then takes the bits
# from the first section whose address is 0. Written-in addends should make it pass; other bytes there should make clang fail.
set -uo pipefail
. "$(dirname "$0")/common.sh"
. "$wide/tools.sh"
out=$W/results/goshared
mkdir -p "$out"
export GOTOOLCHAIN=local CGO_ENABLED=1 GOROOT=$W/go
try() {
    local name=$1 compiler=$2 extra=$3
    if [ "$compiler" = gcc ]; then real=gcc CXX=g++; else target_env "$target" "$compiler"; real=$tools/cc CXX=$tools/c++; fi
    printf '#!/bin/sh\ncase " $* " in *" -shared "*) exec %s "$@" %s ;; esac\nexec %s "$@"\n' "$real" "$extra" "$real" > "$W/bin/cc-$name"
    chmod +x "$W/bin/cc-$name"
    export GOCACHE=$W/cache-$name CC=$W/bin/cc-$name CXX
    (cd "$W/go/src/cmd/cgo/internal/testshared" && "$W/go/bin/go" test -count=1 -v -run 'TestGCData|TestTestInstalledShared' . > "$out/$name.log" 2>&1)
    echo "== $name: $extra"
    grep -E '^\s*(--- |x\[)' "$out/$name.log"
}
target=$2
try tonic tonic ''
try tonic-addends tonic -Wl,--apply-dynamic-relocs
try clang clang ''
try clang-no-start-files clang -nostartfiles
try clang-no-start-files-addends clang '-nostartfiles -Wl,--apply-dynamic-relocs'
try gcc gcc ''
true
