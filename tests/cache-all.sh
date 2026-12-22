#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

output=$out
bootstrap_targets="x86_64-linux-none aarch64-linux-none x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu wasm32-freestanding wasm64-freestanding"
link_targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu x86_64-linux-gnu.2.17 x86_64-linux-gnu.2.28 x86_64-linux-gnu.2.32 x86_64-linux-gnu.2.33 x86_64-linux-gnu.2.34 x86_64-linux-gnu.2.38 aarch64-linux-gnu aarch64-linux-gnu.2.18 aarch64-linux-gnu.2.28 aarch64-linux-gnu.2.32 aarch64-linux-gnu.2.33 aarch64-linux-gnu.2.34 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"
asan_targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-windows-gnu"
ubsan_targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"
tsan_targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos"

for target in $bootstrap_targets; do
    if [ -d "$install/lib/$target" ]; then
        find "$install/lib/$target" -type f \( -name '*.a' -o -name '*.o' -o -name '*.so' -o -name '*.dylib' -o -name '*.dll' -o -name '*.lib' \) -exec rm -f {} +
    fi
done
for target in $bootstrap_targets; do
    if [ -d "$install/lib/$target" ]; then
        leftover=$(find "$install/lib/$target" -type f \( -name '*.a' -o -name '*.o' -o -name '*.so' -o -name '*.dylib' -o -name '*.dll' -o -name '*.lib' \) -print | head -n 1)
        if [ -n "$leftover" ]; then
            echo "cache-all: shipped piece still present: $leftover" >&2
            exit 1
        fi
    fi
done

timed_link() {
    _tl_dir=$1
    _tl_label=$2
    _tl_trace=$3
    shift 3
    python3 - "$_tl_dir/timings.tsv" "$_tl_label" "$_tl_trace" "$@" <<'PY'
import subprocess
import sys
import time

timings, label, trace, command = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
started = time.monotonic()
with open(trace, "wb") as handle:
    proc = subprocess.run(command, stderr=handle)
elapsed = time.monotonic() - started
with open(timings, "a", encoding="utf-8") as handle:
    handle.write("%s\t%.6f\t%d\n" % (label, elapsed, proc.returncode))
sys.exit(proc.returncode)
PY
}

link_one() {
    _lo_dir=$1
    _lo_label=$2
    shift 2
    timed_link "$_lo_dir" "$_lo_label" "$_lo_dir/$_lo_label.trace" "$@"
}

run_links() {
    _rl_pass=$1
    _rl_dir=$scratch/$_rl_pass
    mkdir -p "$_rl_dir"
    : >"$_rl_dir/timings.tsv"
    for target in $link_targets; do
        extension=
        case $target in
        *-windows*) extension=.exe ;;
        esac
        link_one "$_rl_dir" "hello-$target" "$tonic" cc -target "$target" -O2 "$hello_source" -o "$out/hello-$target$extension"
        link_one "$_rl_dir" "cxx-$target" "$tonic" c++ -target "$target" -O2 "$programs/cxx.cpp" -o "$out/cxx-$target$extension"
    done
    for target in $asan_targets; do
        extension=
        case $target in
        *-windows*) extension=.exe ;;
        esac
        link_one "$_rl_dir" "asan-c-$target" "$tonic" cc -target "$target" -O0 -g -fsanitize=address \
            "$programs/asan.c" -o "$out/asan-c-$target$extension"
        link_one "$_rl_dir" "asan-cxx-$target" "$tonic" c++ -target "$target" -O0 -g -fsanitize=address \
            -fsanitize-link-c++-runtime "$programs/asan.cpp" -o "$out/asan-cxx-$target$extension"
    done
    for target in $ubsan_targets; do
        extension=
        case $target in
        *-windows*) extension=.exe ;;
        esac
        link_one "$_rl_dir" "ubsan-c-$target" "$tonic" cc -target "$target" -O0 -g -fsanitize=undefined \
            "$programs/ubsan.c" -o "$out/ubsan-c-$target$extension"
        link_one "$_rl_dir" "ubsan-cxx-$target" "$tonic" c++ -target "$target" -O0 -g -fsanitize=undefined,vptr \
            "$programs/ubsan.cpp" -o "$out/ubsan-cxx-$target$extension"
    done
    for target in $tsan_targets; do
        extension=
        case $target in
        *-windows*) extension=.exe ;;
        esac
        extra=
        case $target in
        *-macos) ;;
        *) extra=--driver-mode=g++ ;;
        esac
        link_one "$_rl_dir" "tsan-c-$target" "$tonic" cc -target "$target" -O0 -g -fsanitize=thread \
            "$programs/tsan.c" -o "$out/tsan-c-$target$extension"
        link_one "$_rl_dir" "tsan-cxx-$target" "$tonic" c++ $extra -target "$target" -O0 -g -fsanitize=thread \
            "$programs/tsan.cpp" -o "$out/tsan-cxx-$target$extension"
    done
}

run_program() {
    _rp_target=$1
    _rp_program=$2
    _rp_expected=$3
    _rp_label=$4
    _rp_status=0
    set +e
    run_target "$_rp_target" "$out" "$_rp_program" >"$out/$_rp_label.out" 2>&1
    _rp_status=$?
    set -e
    if [ "$_rp_status" -eq 77 ]; then
        echo "cache-all: run $_rp_label ($_rp_target): skipped"
        return 0
    fi
    if [ "$_rp_status" -ne 0 ]; then
        echo "cache-all: run $_rp_label ($_rp_target) exited $_rp_status" >&2
        cat "$out/$_rp_label.out" >&2
        exit 1
    fi
    _rp_output=$(cat "$out/$_rp_label.out")
    if [ "$_rp_output" != "$_rp_expected" ]; then
        echo "cache-all: run $_rp_label ($_rp_target) printed '$_rp_output', expected '$_rp_expected'" >&2
        exit 1
    fi
    echo "cache-all: run $_rp_label ($_rp_target): $_rp_output"
}

export TONIC_GLOBAL_CACHE_DIR=$scratch/cache-all
export TONIC_CACHE_TRACE=1
run_links cold

built() {
    _bu_label=$1
    shift
    expect_entries "$_bu_label" "$scratch/cold/$_bu_label.trace" "$@"
}

for target in $link_targets; do
    built "hello-$target" 0 0 libc++.a libc++abi.a
    case $target in
    *-gnu.*) built "cxx-$target" 0 2 libc++.a libc++abi.a ;;
    *) built "cxx-$target" 2 0 libc++.a libc++abi.a ;;
    esac
    case $target in
    *-macos) built "hello-$target" 0 0 libunwind.a ;;
    *-gnu.*)
        built "hello-$target" 0 1 libunwind.a
        built "cxx-$target" 0 1 libunwind.a
        ;;
    *)
        built "hello-$target" 1 0 libunwind.a
        built "cxx-$target" 0 1 libunwind.a
        ;;
    esac
    case $target in
    *-linux-gnu*) built "hello-$target" 1 0 libc.so ;;
    esac
done
for target in $asan_targets; do
    set -- libclang_rt.asan_static.a libclang_rt.asan.a libclang_rt.asan_cxx.a libclang_rt.asan_osx_dynamic.dylib \
        libclang_rt.asan_dynamic_runtime_thunk_osx.a libclang_rt.asan_dynamic-x86_64.dll libclang_rt.asan_dynamic_runtime_thunk-x86_64.a
    case $target in
    *-macos)
        built "asan-c-$target" 1 0 "$@"
        built "asan-cxx-$target" 1 1 "$@"
        ;;
    *-windows-*)
        built "asan-c-$target" 2 0 "$@"
        built "asan-cxx-$target" 0 2 "$@"
        ;;
    *)
        built "asan-c-$target" 2 0 "$@"
        built "asan-cxx-$target" 1 2 "$@"
        ;;
    esac
done
for target in $ubsan_targets; do
    built "ubsan-c-$target" 1 0 libclang_rt.ubsan_standalone.a libclang_rt.ubsan_standalone_cxx.a
    built "ubsan-cxx-$target" 1 1 libclang_rt.ubsan_standalone.a libclang_rt.ubsan_standalone_cxx.a
done
for target in $tsan_targets; do
    set -- libclang_rt.tsan.a libclang_rt.tsan_cxx.a libclang_rt.tsan_osx_dynamic.dylib
    built "tsan-c-$target" 1 0 "$@"
    case $target in
    *-macos) built "tsan-cxx-$target" 0 1 "$@" ;;
    *) built "tsan-cxx-$target" 1 1 "$@" ;;
    esac
done
echo "cache-all: the cold pass built every piece once"

cxx_expected="cxx shapes=7 a=3 caught=3 sum=1998"
for target in $link_targets; do
    extension=
    case $target in
    *-windows*) extension=.exe ;;
    esac
    run_program "$target" "$out/hello-$target$extension" hello "hello-$target"
    run_program "$target" "$out/cxx-$target$extension" "$cxx_expected" "cxx-$target"
done

awk -F '\t' '{ total += $2; if ($2 > max) { max = $2; label = $1 } } END { printf "cache-all: cold total %.2fs, slowest request %.2fs (%s)\n", total, max, label }' \
    "$scratch/cold/timings.tsv"

run_links warm
warm_builds=0
for trace in "$scratch"/warm/*.trace; do
    warm_builds=$((warm_builds + $(count_builds "$trace")))
done
if [ "$warm_builds" -ne 0 ]; then
    echo "cache-all: warm pass built $warm_builds pieces" >&2
    for trace in "$scratch"/warm/*.trace; do
        if [ "$(count_builds "$trace")" -ne 0 ]; then
            echo "== $trace" >&2
            cat "$trace" >&2
        fi
    done
    exit 1
fi
echo "cache-all: warm pass reported zero build lines"
sh -n "$here/cache-all.sh" "$here/cache-common.sh"
echo "cache-all: PASS"
