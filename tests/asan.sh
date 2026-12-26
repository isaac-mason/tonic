#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd)
. "$here/host.sh"
targets=${TONIC_ASAN_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"}
report="AddressSanitizer: heap-use-after-free"
mismatch="AddressSanitizer: alloc-dealloc-mismatch (operator new vs free)"
export TONIC_GLOBAL_CACHE_DIR=${TONIC_GLOBAL_CACHE_DIR:-$output/tonic-cache}

place_runtime() {
    found=$(tr -d '\r' < "$output/asan-c-$target.pieces" | while read -r _ _ directory _; do
        if [ -f "$directory/$1" ]; then echo "$directory/$1"; fi
    done | sort -u)
    if [ ! -f "$found" ]; then
        echo "asan: $target linked no $1: $found" >&2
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
    status=0
    options=symbolize=0${5:+:$5}
    if [ "$host_arch" = aarch64 ] && [ "$target" = x86_64-windows-gnu ]; then
        options=$options:windows_hook_rtl_allocators=true
    fi
    run_target "$target" "$output" env ASAN_OPTIONS="$options" "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -eq 77 ]; then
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

check_unsupported() {
    name=$1
    compiler=$2
    source=$3
    log=$output/asan-$name-$target.log
    "$tonic" "$compiler" -target "$target" -fsanitize=address -c "$source" -o "$output/$name.obj" || return 1
    test -s "$output/$name.obj" || return 1
    "$tonic" "$compiler" -target "$target" -fsanitize=address -### "$source" > "$log" 2>&1 || true
    grep -Fq -- '-fsanitize=address' "$log" || return 1
    if "$tonic" "$compiler" -target "$target" -fsanitize=address "$source" -o "$output/asan-$name-$target.exe" > "$log" 2>&1 ||
        ! grep -Fq "AddressSanitizer is not supported for $target" "$log"; then
        printf '%s %s expected an unsupported target error\n' "$target" "$name" >&2
        cat "$log" >&2
        return 1
    fi
    printf '%s %s rejected -\n' "$target" "$name"
}

check_in_place() {
    directory=$output/in-place-$target
    mkdir -p "$directory"
    "$tonic" cc -target "$target" -O0 -g -fsanitize=address asan.c -o "$directory/asan" || return 1
    status=0
    run_target "$target" "$directory" "$directory/asan" > "$directory/asan.out" 2>&1 || status=$?
    if [ $status -ne 77 ] && { [ $status -eq 0 ] || ! grep -q "$report" "$directory/asan.out"; }; then
        printf '%s in-place failed(%s)\n' "$target" "$status" >&2
        cat "$directory/asan.out" >&2
        return 1
    fi
}

check_own_new() {
    program=$output/asan-own-new-$target
    "$tonic" c++ -target "$target" -O0 -g -fsanitize=address $search_path own_new.cpp -o "$program" || return 1
    status=0
    run_target "$target" "$output" "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -ne 77 ] && { [ $status -ne 0 ] || ! grep -q '^own new 1, own delete 1$' "$program.out"; }; then
        printf '%s own-new failed(%s)\n' "$target" "$status" >&2
        cat "$program.out" >&2
        return 1
    fi
}

passed=
cd "$here/programs"
failed=0
for target in $targets; do
    extension=
    case $target in
    aarch64-windows-gnu)
        check_unsupported c cc asan.c || failed=1
        check_unsupported cxx c++ asan.cpp || failed=1
        continue
        ;;
    x86_64-windows-gnu)
        extension=.exe
        ;;
    esac
    search_path=
    case $target in
    *-macos*) search_path=-fno-rtlib-add-rpath ;;
    esac
    TONIC_CACHE_TRACE=1 "$tonic" cc -target "$target" -O0 -g -fsanitize=address $search_path asan.c -o "$output/asan-c-$target$extension" \
        2> "$output/asan-c-$target.pieces" || {
        cat "$output/asan-c-$target.pieces" >&2
        exit 1
    }
    case $target in
    x86_64-windows-gnu)
        place_runtime libclang_rt.asan_dynamic-x86_64.dll
        ;;
    *-macos*)
        place_runtime libclang_rt.asan_osx_dynamic.dylib
        ;;
    esac
    "$tonic" cc -target "$target" -fsanitize=address -### asan.c 2> "$output/asan-$target.trace"
    if ! grep -q -- '-fsanitize-system-ignorelist=[^ ]*asan_ignorelist.txt' "$output/asan-$target.trace"; then
        echo "$target: asan's own ignore list is not used"
        failed=1
    fi
    if [ "$host_os" = macos ] && [ "$(target_os "$target")" = macos ]; then
        paths=$(otool -l "$output/asan-c-$target$extension" | awk '/cmd LC_RPATH/ {getline; getline; print $2}')
        test "$paths" = '@executable_path'
    fi
    check "$target" c "$output/asan-c-$target$extension" || failed=1
    case $target in
    *-windows-gnu)
        names_runtime_source asan "$output/asan-c-$target$extension" || failed=1
        names_runtime_source asan "$output/libclang_rt.asan_dynamic-x86_64.dll" || failed=1
        ;;
    *-linux-*)
        names_runtime_source asan "$output/asan-c-$target" || failed=1
        exports_only_runtime address || failed=1
        "$tonic" cc -target "$target" -O0 -g -fPIE -pie -fsanitize=address asan.c -o "$output/asan-pie-$target"
        check "$target" pie "$output/asan-pie-$target" || failed=1
        ;;
    esac
    "$tonic" c++ -target "$target" -O0 -g -fsanitize=address $search_path asan.cpp -o "$output/asan-cxx-$target$extension"
    check "$target" cxx "$output/asan-cxx-$target$extension" || failed=1
    case $target in
    *-linux-* | *-macos*)
        "$tonic" c++ -target "$target" -O0 -g -fsanitize=address $search_path asan_mismatch.cpp -o "$output/asan-mismatch-$target"
        check "$target" mismatch "$output/asan-mismatch-$target" "$mismatch" alloc_dealloc_mismatch=1 || failed=1
        check_own_new || failed=1
        ;;
    esac
    case $target in
    *-macos*) check_in_place || failed=1 ;;
    esac
done
wanted="c cxx"
if [ "$host_os" = linux ]; then wanted="$wanted pie"; fi
if [ "$host_os" != windows ]; then wanted="$wanted mismatch"; fi
if [ "$host_arch-$host_os" != aarch64-windows ]; then
    require_native "$passed" $wanted || failed=1
fi
exit $failed
