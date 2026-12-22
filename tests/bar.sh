#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/tests/host.sh"
. "$root/pins"
python=python3
if [ "$host_os" = windows ]; then python=python; fi
if [ "${1:-}" = --summary ]; then
    shift
    exec "$python" -B "$root/tests/bar/report.py" "$@"
fi
if [ "$#" -ne 5 ]; then
    echo "usage: tests/bar.sh <tonic> <clang> <release archive> <work directory> <results directory>" >&2
    echo "       tests/bar.sh --summary <directory of results-*> [build run JSON]" >&2
    exit 2
fi
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
clang=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
archive=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
mkdir -p "$4" "$5"
work=$(cd "$4" && pwd)
results=$(cd "$5" && pwd)
cd "$root"
host=$host_arch-$host_os
test "$host" = "${TONIC_BAR_HOST:-$host}"
"$clang" --version | grep -Fq "clang version ${llvm_tag#llvmorg-}"
"$tonic" --version | grep -Fq "clang version ${llvm_tag#llvmorg-}"
echo "$host" > "$results/host"
digest "$tonic" > "$results/tonic.sha256"
digest "$archive" > "$results/archive.sha256"
source_file=$(dirname "$archive")/tonic-$host.build.json
case $archive in *-practice.*) source_file=$(dirname "$archive")/tonic-$host-practice.build.json ;; esac
rm -f "$results/build.json"
if [ -f "$source_file" ]; then cp "$source_file" "$results/build.json"; fi
status=0
if [ "${TONIC_BAR_EARLY_UPDATE:-0}" = 1 ]; then
    "$python" -B tests/bar/update.py "$results" --evidence || status=1
fi
if [ ! -f "$results/baseline.txt" ]; then
    "$clang" --version | head -1 > "$results/baseline.txt"
fi
if [ "${TONIC_BAR_REUSE:-0}" != 1 ]; then
    for suite in programs asan tsan ubsan; do
        "tests/$suite.sh" "$tonic" "$work/$suite" > "$results/$suite.txt" || {
            echo "$suite failed" >&2
            status=1
        }
    done
fi
TONIC_REAL_FETCH_ONLY=1 TONIC_REAL_PROJECTS="zstd sqlite box2d" tests/real/run.sh "$tonic" "$work/real"

"$python" -B tests/bar/matrix.py "$tonic" "$work/matrix" "$results"
tests/run-programs.sh "$work/programs" tests/bar/targets.txt > "$results/runs.txt" || :
for target in x86_64-windows-gnu aarch64-windows-gnu; do
    for compiler in cc c++; do
        case $compiler in cc) src=tsan.c ;; c++) src=tsan.cpp ;; esac
        log=$results/$target-$src.log
        if ! "$tonic" "$compiler" -target "$target" -fsanitize=thread "tests/programs/$src" -o "$work/tsan.exe" > "$log" 2>&1 &&
            grep -Eq "unsupported.*fsanitize=thread.*${target%%-*}.*windows|ThreadSanitizer is not supported for $target" "$log"; then
            echo "$target $compiler rejected"
        else
            echo "$target $compiler failed"
        fi
    done
done > "$results/tsan-negative.txt"

compile_start=$("$python" -B -c 'import time; print(time.monotonic())')
"$python" tests/bar/compile.py "$tonic" "$clang" "$work/real/source" "$results" || status=1
"$python" -B -c 'import sys, time; print(f"{time.monotonic() - float(sys.argv[1]):.3f}")' \
    "$compile_start" > "$results/compile.time"
upstream_bin=$(dirname "$clang")
if [ -e "$upstream_bin/llvm-dlltool" ] || [ -e "$upstream_bin/llvm-dlltool.exe" ]; then
    tests/tools.sh "$tonic" "$results" "$upstream_bin" || status=1
else
    tests/tools.sh "$tonic" "$results" || status=1
fi
if [ "${TONIC_BAR_EARLY_UPDATE:-0}" = 1 ]; then
    "$python" -B tests/bar/update.py "$results" --evidence || status=1
else
    tests/bar/update.sh "$tonic" "$results" || status=1
fi
"$python" -B tests/bar/report.py "$results" --measure "$archive" "$(dirname "$tonic")" || status=1
exit "$status"
