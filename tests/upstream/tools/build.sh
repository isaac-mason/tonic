#!/usr/bin/env bash
set -euo pipefail

if [ $# -lt 3 ]; then
    echo "usage: tests/upstream/tools/build.sh TONIC LLVM_SOURCES OUTPUT [PROGRAM...]" >&2
    exit 2
fi
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
sources=$(cd "$2" && pwd)
mkdir -p "$3"
output=$(cd "$3" && pwd)
shift 3
[ $# -gt 0 ] || set -- FileCheck not count split-file
if command -v cygpath > /dev/null 2>&1; then
    root=$(cygpath -am "$root")
    tonic=$(cygpath -am "$tonic")
    sources=$(cygpath -am "$sources")
    output=$(cygpath -am "$output")
fi

cmake -S "$sources/llvm" -B "$output" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
    -DTONIC_EXECUTABLE="$tonic" \
    -DLLVM_EXTERNAL_PROJECTS=cache-programs \
    -DLLVM_EXTERNAL_CACHE_PROGRAMS_SOURCE_DIR="$root/tests/cache-programs" \
    -DLLVM_TARGETS_TO_BUILD=host \
    -DLLVM_INCLUDE_BENCHMARKS=OFF \
    -DLLVM_INCLUDE_EXAMPLES=OFF \
    -DLLVM_INCLUDE_TESTS=OFF \
    -DLLVM_ENABLE_LIBEDIT=OFF \
    -DLLVM_ENABLE_LIBXML2=OFF \
    -DLLVM_ENABLE_ZLIB=OFF \
    -DLLVM_ENABLE_ZSTD=OFF
cmake --build "$output" --target "$@" ${TONIC_JOBS:+-j "$TONIC_JOBS"}
