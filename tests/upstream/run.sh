#!/usr/bin/env bash
set -euo pipefail

if [ $# -lt 6 ]; then
    echo "usage: tests/upstream/run.sh SUITE tonic|clang EXECUTABLE LLVM_SOURCES WORK TARGET [LIT_ARGUMENTS...]" >&2
    exit 2
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
suite=$1
kind=$2
executable=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
llvm=$(cd "$4" && pwd)
mkdir -p "$5/bin"
work=$(cd "$5" && pwd)
target=$6
shift 6

case $suite in
libcxx | libcxxabi) config=libcxx ;;
asan | builtins | tsan | ubsan) config=compiler-rt ;;
*) echo "run: there is no suite $suite" >&2; exit 2 ;;
esac
case $kind in
tonic) c="\"$executable\" cc" cxx="\"$executable\" c++" ;;
clang) c="\"$executable\"" cxx="\"$executable\" --driver-mode=g++" ;;
*) echo "run: expected tonic or clang, not $kind" >&2; exit 2 ;;
esac
printf '#!/bin/sh\nexec %s "$@"\n' "$c" > "$work/bin/clang"
printf '#!/bin/sh\nexec %s "$@"\n' "$cxx" > "$work/bin/clang++"
chmod +x "$work/bin/clang" "$work/bin/clang++"

output=$work/$suite-$target.json
rm -f "$output"
"$(command -v python3 || command -v python)" -B "$llvm/llvm/utils/lit/lit.py" -v ${TONIC_JOBS:+-j "$TONIC_JOBS"} \
    --output "$output" --param suite="$suite" --param kind="$kind" --param llvm="$llvm" \
    --param work="$work/$suite-$target" --param bin="$work/bin" --param target="$target" --param tools="${TONIC_TEST_TOOLS:-}" "$@" "$here/$config"
[ -f "$output" ] || echo '{"tests": []}' > "$output"
