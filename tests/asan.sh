#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd)
. "$here/host.sh"
targets=${TONIC_ASAN_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"}
report="AddressSanitizer: heap-use-after-free"

check() {
    target=$1
    name=$2
    program=$3
    status=0
    options=symbolize=0
    if [ "$host_arch" = aarch64 ] && [ "$target" = x86_64-windows-gnu ]; then
        options=$options:windows_hook_rtl_allocators=true
    fi
    run_target "$target" "$output" env ASAN_OPTIONS="$options" "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -eq 77 ]; then
        printf '%s %s built %s\n' "$target" "$name" "$(digest "$program")"
        return 0
    fi
    if [ $status -eq 0 ] || ! grep -q "$report" "$program.out" || grep -q '^after$' "$program.out"; then
        printf '%s %s failed(%s) %s\n' "$target" "$name" "$status" "$(digest "$program")"
        cat "$program.out"
        return 1
    fi
    printf '%s %s passed %s\n' "$target" "$name" "$(digest "$program")"
}

cd "$here/programs"
failed=0
for target in $targets; do
    extension=
    case $target in
    *windows*) extension=.exe ;;
    esac
    case $target in
    *windows*) cp "$(dirname "$tonic")/lib/$target/libclang_rt.asan_dynamic-${target%%-*}.dll" "$output/" ;;
    esac
    "$tonic" cc -target "$target" -O0 -g -fsanitize=address asan.c -o "$output/asan-c-$target$extension"
    check "$target" c "$output/asan-c-$target$extension" || failed=1
    "$tonic" c++ -target "$target" -O0 -g -fsanitize=address asan.cpp -o "$output/asan-cxx-$target$extension"
    check "$target" cxx "$output/asan-cxx-$target$extension" || failed=1
done
exit $failed
