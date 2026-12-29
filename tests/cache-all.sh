#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"
. "$here/rows.sh"

output=$out
bootstrap_targets="x86_64-linux-none aarch64-linux-none x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu wasm32-freestanding wasm64-freestanding"
link_targets="x86_64-linux-android aarch64-linux-android x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu x86_64-linux-gnu.2.17 x86_64-linux-gnu.2.28 x86_64-linux-gnu.2.32 x86_64-linux-gnu.2.33 x86_64-linux-gnu.2.34 x86_64-linux-gnu.2.38 aarch64-linux-gnu aarch64-linux-gnu.2.18 aarch64-linux-gnu.2.28 aarch64-linux-gnu.2.32 aarch64-linux-gnu.2.33 aarch64-linux-gnu.2.34 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"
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
    python3 - "$_tl_dir/$_tl_label.timing" "$_tl_label" "$_tl_trace" "$@" <<'PY'
import subprocess
import sys
import time

timings, label, trace, command = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
started = time.monotonic()
with open(trace, "wb") as handle:
    proc = subprocess.run(command, stderr=handle)
elapsed = time.monotonic() - started
with open(timings, "w", encoding="utf-8") as handle:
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

extension_of() {
    case $1 in
    *-windows*) echo .exe ;;
    esac
}

link_programs() {
    extension=$(extension_of "$2")
    link_one "$1" "hello-$2" "$tonic" cc -target "$2" -O2 "$hello_source" -o "$out/hello-$2$extension"
    link_one "$1" "cxx-$2" "$tonic" c++ -target "$2" -O2 "$programs/cxx.cpp" -o "$out/cxx-$2$extension"
}

link_asan() {
    extension=$(extension_of "$2")
    link_one "$1" "asan-c-$2" "$tonic" cc -target "$2" -O0 -g -fsanitize=address \
        "$programs/asan.c" -o "$out/asan-c-$2$extension"
    link_one "$1" "asan-cxx-$2" "$tonic" c++ -target "$2" -O0 -g -fsanitize=address \
        -fsanitize-link-c++-runtime "$programs/asan.cpp" -o "$out/asan-cxx-$2$extension"
}

link_ubsan() {
    extension=$(extension_of "$2")
    link_one "$1" "ubsan-c-$2" "$tonic" cc -target "$2" -O0 -g -fsanitize=undefined \
        "$programs/ubsan.c" -o "$out/ubsan-c-$2$extension"
    link_one "$1" "ubsan-cxx-$2" "$tonic" c++ -target "$2" -O0 -g -fsanitize=undefined,vptr \
        "$programs/ubsan.cpp" -o "$out/ubsan-cxx-$2$extension"
}

link_tsan() {
    extension=$(extension_of "$2")
    extra=
    case $2 in
    *-macos) ;;
    *) extra=--driver-mode=g++ ;;
    esac
    link_one "$1" "tsan-c-$2" "$tonic" cc -target "$2" -O0 -g -fsanitize=thread \
        "$programs/tsan.c" -o "$out/tsan-c-$2$extension"
    link_one "$1" "tsan-cxx-$2" "$tonic" c++ $extra -target "$2" -O0 -g -fsanitize=thread \
        "$programs/tsan.cpp" -o "$out/tsan-cxx-$2$extension"
}

finish_links() {
    run_rows
    if [ "$rows_failed" -ne 0 ]; then
        echo "cache-all: $rows_failed of $row_count links failed" >&2
        for _fl_trace in "$1"/*.trace; do
            if ! tail -n 1 "${_fl_trace%.trace}.timing" | grep -q '	0$'; then
                echo "== $_fl_trace" >&2
                cat "$_fl_trace" >&2
            fi
        done
        exit 1
    fi
}

run_links() {
    _rl_dir=$scratch/$1
    mkdir -p "$_rl_dir"
    begin_rows "$scratch/rows"
    for target in $link_targets; do
        case $target in *-gnu.*) continue ;; esac
        row link_programs "$_rl_dir" "$target"
    done
    finish_links "$_rl_dir"
    begin_rows "$scratch/rows"
    for target in $link_targets; do
        case $target in *-gnu.*) row link_programs "$_rl_dir" "$target" ;; esac
    done
    for target in $asan_targets; do row link_asan "$_rl_dir" "$target"; done
    for target in $tsan_targets; do row link_tsan "$_rl_dir" "$target"; done
    for target in $ubsan_targets; do row link_ubsan "$_rl_dir" "$target"; done
    finish_links "$_rl_dir"
    link_one "$_rl_dir" static-unwind "$tonic" cc -target x86_64-linux-gnu -static-libgcc "$hello_source" -o "$out/static-unwind"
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

export TONIC_GLOBAL_CACHE_DIR=${TONIC_COLD_CACHE_DIR:-$scratch/cache-all}
if [ -e "$TONIC_GLOBAL_CACHE_DIR" ]; then
    echo "cache-all: the cold cache $TONIC_GLOBAL_CACHE_DIR is already there" >&2
    exit 1
fi
export TONIC_CACHE_TRACE=1
run_links cold

built() {
    _bu_label=$1
    shift
    expect_entries "$_bu_label" "$scratch/cold/$_bu_label.trace" "$@"
}

for target in $link_targets; do
    built "hello-$target" 0 0 libc++.a libc++abi.a
    built "cxx-$target" 2 0 libc++.a libc++abi.a
    case $target in
    *-macos) built "hello-$target" 0 0 libunwind.a ;;
    *-linux-android)
        built "hello-$target" 0 0 libunwind.a
        built "cxx-$target" 1 0 libunwind.a
        ;;
    *-linux-gnu*)
        case $target in
        *-gnu.*) built "hello-$target" 0 1 libgcc_s.so ;;
        *) built "hello-$target" 1 0 libgcc_s.so ;;
        esac
        built "cxx-$target" 0 1 libgcc_s.so
        built "hello-$target" 0 0 libunwind.a
        built "cxx-$target" 0 0 libunwind.a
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
built static-unwind 1 0 libunwind.a
built static-unwind 0 0 libgcc_s.so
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
    "$scratch"/cold/*.timing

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
