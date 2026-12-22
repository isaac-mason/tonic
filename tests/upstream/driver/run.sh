#!/usr/bin/env bash
set -euo pipefail

if [ $# -lt 4 ]; then
    echo "usage: tests/upstream/driver/run.sh TONIC LLVM_SOURCES TOOLS WORK [LIT_ARGUMENTS...]" >&2
    exit 2
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
llvm=$(cd "$2" && pwd)
tools=$(cd "$3" && pwd)
mkdir -p "$4"
work=$(cd "$4" && pwd)
shift 4

mkdir -p "$work/tonic/bin"
cp -f "$tonic" "$work/tonic/bin/clang"
ln -sfn "$(dirname "$tonic")/lib" "$work/tonic/bin/lib"

"$(command -v python3 || command -v python)" -B "$llvm/llvm/utils/lit/lit.py" -v ${TONIC_JOBS:+-j "$TONIC_JOBS"} \
    --param tonic="$work/tonic/bin/clang" --param llvm="$llvm" --param tools="$tools" --param work="$work/tests" "$@" "$here"
