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
rm -f "$results/build.json"
if [ -f "$source_file" ]; then cp "$source_file" "$results/build.json"; fi
status=0
if [ "${TONIC_BAR_EARLY_UPDATE:-0}" = 1 ]; then
    "$python" -B tests/bar/update.py "$results" --evidence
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
TONIC_REAL_FETCH_ONLY=1 tests/real/run.sh "$tonic" "$work/real"

"$python" -B tests/bar/matrix.py "$tonic" "$work/matrix" "$results"
output=$work/programs
run_programs() {
    while read -r target minimum; do
        case $target in *-freestanding) continue ;; esac
        extension=
        case $target in *windows*) extension=.exe ;; esac
        for program in hello hello-debug threads cxx; do
            case $target/$program in wasm32-wasi-musl/threads|wasm32-wasi-musl/cxx) continue ;; esac
            case $program in
                hello*) expected=hello ;;
                threads) expected="threads total=10000 sum=20 len=7" ;;
                cxx) expected="cxx shapes=7 a=3 caught=3 sum=1998" ;;
            esac
            path=./$program-$target$extension
            if [ ! -f "$output/$path" ]; then
                echo "$target $program missing"
                continue
            fi
            result=0
            if [ "$target" = wasm32-wasi-musl ]; then
                actual=$(node tests/bar/wasi.js "$output/$path") || result=$?
            else
                actual=$(run_target "$target" "$output" "$path" </dev/null) || result=$?
            fi
            if [ "$result" = 77 ]; then
                echo "$target $program built"
            elif [ "$result" = 0 ] && [ "$(printf '%s' "$actual" | tr -d '\r')" = "$expected" ]; then
                echo "$target $program passed"
            else
                echo "$target $program failed"
                echo "$path returned $result, output $actual" >&2
            fi
        done
    done < tests/bar/targets.txt
}
run_programs > "$results/runs.txt"
for wasm in wasm32-freestanding wasm64-freestanding; do
    if node tests/bar/wasm.js "$output" "$wasm"; then
        printf '%s hello passed\n%s threads passed\n' "$wasm" "$wasm"
    else
        printf '%s hello failed\n%s threads failed\n' "$wasm" "$wasm"
    fi
done >> "$results/runs.txt"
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
