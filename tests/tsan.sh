#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd)
. "$here/host.sh"
targets=${TONIC_TSAN_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos"}
report="ThreadSanitizer: data race"
out_of_memory="ThreadSanitizer: out of memory: allocator is trying to allocate"
emulated="ThreadSanitizer: .*memory layout"
export TONIC_GLOBAL_CACHE_DIR=${TONIC_GLOBAL_CACHE_DIR:-$output/tonic-cache}

place_runtime() {
    found=$(tr -d '\r' < "$output/tsan-c-$target.pieces" | while read -r _ _ directory _; do
        if [ -f "$directory/$1" ]; then echo "$directory/$1"; fi
    done | sort -u)
    if [ ! -f "$found" ]; then
        echo "tsan: $target linked no $1: $found" >&2
        exit 1
    fi
    rm -f "$output/$1"
    cp "$found" "$output/"
}

check() {
    target=$1
    name=$2
    program=$3
    wanted_report=${4:-$report}
    options=symbolize=0${5:+:$5}
    status=0
    run_target "$target" "$output" env TSAN_OPTIONS="$options" "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -eq 77 ] || grep -q "$emulated" "$program.out"; then
        printf '%s %s built %s\n' "$target" "$name" "$(digest "$program")"
        return 0
    fi
    if [ $status -eq 0 ] || ! grep -q "$wanted_report" "$program.out" || grep -q '^after$' "$program.out"; then
        printf '%s %s failed(%s) %s\n' "$target" "$name" "$status" "$(digest "$program")"
        cat "$program.out"
        return 1
    fi
    printf '%s %s passed %s\n' "$target" "$name" "$(digest "$program")"
    passed="$passed $target/$name"
}

check_in_place() {
    directory=$output/in-place-$target
    mkdir -p "$directory"
    "$tonic" cc -target "$target" -O0 -g -fsanitize=thread tsan.c -o "$directory/tsan" || return 1
    status=0
    run_target "$target" "$directory" "$directory/tsan" > "$directory/tsan.out" 2>&1 || status=$?
    if [ $status -ne 77 ] && { [ $status -eq 0 ] || ! grep -q "$report" "$directory/tsan.out"; }; then
        printf '%s in-place failed(%s)\n' "$target" "$status" >&2
        cat "$directory/tsan.out" >&2
        return 1
    fi
}

check_dispatch() {
    program=$output/tsan-dispatch-$target
    "$tonic" cc -target "$target" -O0 -g -fsanitize=thread $search_path tsan_dispatch.c -o "$program" || return 1
    status=0
    run_target "$target" "$output" "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -ne 77 ] && { [ $status -ne 0 ] || grep -q "$report" "$program.out"; }; then
        printf '%s dispatch failed(%s)\n' "$target" "$status" >&2
        cat "$program.out" >&2
        return 1
    fi
}

check_own_new() {
    program=$output/tsan-own-new-$target
    "$tonic" c++ -target "$target" -O0 -g -fsanitize=thread $search_path own_new.cpp -o "$program" || return 1
    status=0
    run_target "$target" "$output" "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -ne 77 ] && { [ $status -ne 0 ] || ! grep -q '^own new 1, own delete 1$' "$program.out"; }; then
        printf '%s own-new failed(%s)\n' "$target" "$status" >&2
        cat "$program.out" >&2
        return 1
    fi
}

check_library() {
    program=$output/tsan-library-$target
    "$tonic" c++ -target "$target" -O1 -g -fsanitize=thread $search_path tsan_library.cpp -o "$program" || return 1
    status=0
    run_target "$target" "$output" env TSAN_OPTIONS=symbolize=0 "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -eq 77 ] || grep -q "$emulated" "$program.out"; then
        return 0
    fi
    if [ $status -ne 0 ] || [ "$(tail -n 1 "$program.out" | tr -d '\r')" != done ]; then
        printf '%s library failed(%s)\n' "$target" "$status" >&2
        cat "$program.out" >&2
        return 1
    fi
}

passed=
cd "$here/programs"
failed=0
for target in $targets; do
    search_path=
    case $target in
    *-macos*) search_path=-fno-rtlib-add-rpath ;;
    esac
    TONIC_CACHE_TRACE=1 "$tonic" cc -target "$target" -O0 -g -fsanitize=thread $search_path tsan.c -o "$output/tsan-c-$target" \
        2> "$output/tsan-c-$target.pieces" || {
        cat "$output/tsan-c-$target.pieces" >&2
        exit 1
    }
    case $target in
    *-macos*)
        place_runtime libclang_rt.tsan_osx_dynamic.dylib
        ;;
    esac
    if [ "$host_os" = macos ] && [ "$(target_os "$target")" = macos ]; then
        paths=$(otool -l "$output/tsan-c-$target" | awk '/cmd LC_RPATH/ {getline; getline; print $2}')
        test "$paths" = '@executable_path'
    fi
    check "$target" c "$output/tsan-c-$target" || failed=1
    case $target in
    *-linux-*)
        names_runtime_source tsan/rtl "$output/tsan-c-$target" || failed=1
        exports_only_runtime thread || failed=1
        "$tonic" cc -target "$target" -O0 -g -fPIE -pie -fsanitize=thread tsan.c -o "$output/tsan-pie-$target"
        check "$target" pie "$output/tsan-pie-$target" || failed=1
        ;;
    esac
    "$tonic" c++ -target "$target" -O0 -g -fsanitize=thread $search_path tsan.cpp -o "$output/tsan-cxx-$target"
    if [ "$host_os" = macos ] && [ "$(target_os "$target")" = macos ]; then
        paths=$(otool -l "$output/tsan-cxx-$target" | awk '/cmd LC_RPATH/ {getline; getline; print $2}')
        test "$paths" = '@executable_path'
    fi
    check "$target" cxx "$output/tsan-cxx-$target" || failed=1
    "$tonic" c++ -target "$target" -O0 -g -fsanitize=thread $search_path tsan_new.cpp -o "$output/tsan-new-$target"
    check "$target" new "$output/tsan-new-$target" "$out_of_memory" allocator_may_return_null=1 || failed=1
    check_library || failed=1
    case $target in
    *-macos*)
        check_in_place || failed=1
        check_dispatch || failed=1
        check_own_new || failed=1
        ;;
    esac
done
wanted="c cxx new"
if [ "$host_os" = linux ]; then wanted="$wanted pie"; fi
if [ "$host_os" != windows ]; then
    require_native "$passed" $wanted || failed=1
fi
exit $failed
