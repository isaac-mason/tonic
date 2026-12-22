#!/usr/bin/env bash
set -euo pipefail

if [ $# -ne 3 ]; then
    echo "usage: tests/upstream/tools/build.sh TONIC LLVM_SOURCES OUTPUT" >&2
    exit 2
fi
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")

cmake -S "$2/llvm" -B "$3" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
    -DTONIC_EXECUTABLE="$tonic" \
    -DLLVM_TARGETS_TO_BUILD=host \
    -DLLVM_INCLUDE_BENCHMARKS=OFF \
    -DLLVM_INCLUDE_EXAMPLES=OFF \
    -DLLVM_INCLUDE_TESTS=OFF \
    -DLLVM_ENABLE_LIBEDIT=OFF \
    -DLLVM_ENABLE_LIBXML2=OFF \
    -DLLVM_ENABLE_ZLIB=OFF \
    -DLLVM_ENABLE_ZSTD=OFF
cmake --build "$3" --target FileCheck not count split-file ${TONIC_JOBS:+-j "$TONIC_JOBS"}
