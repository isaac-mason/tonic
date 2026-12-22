#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd)
. "$here/host.sh"
targets=${TONIC_UBSAN_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-macos.11.0 aarch64-macos.11.0 x86_64-windows-gnu aarch64-windows-gnu"}
overflow="runtime error: signed integer overflow: 2147483647 + 1 cannot be represented in type 'int'"
downcast="runtime error: downcast of address"

check() {
    target=$1
    name=$2
    expected=$3
    program=$4
    status=0
    run_target "$target" "$output" "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -eq 77 ]; then
        printf '%s %s built %s\n' "$target" "$name" "$(digest "$program")"
        return 0
    fi
    if [ $status -eq 0 ] || ! grep -q "$expected" "$program.out" || grep -q '^after$' "$program.out"; then
        printf '%s %s failed(%s) %s\n' "$target" "$name" "$status" "$(digest "$program")"
        cat "$program.out"
        return 1
    fi
    if [ "$name" = c ]; then
        status=0
        run_target "$target" "$output" env UBSAN_OPTIONS=halt_on_error=0 "$program" > "$program.out" 2>&1 || status=$?
        if [ $status -eq 0 ] || ! grep -q "$expected" "$program.out" || grep -q '^after$' "$program.out"; then
            printf '%s %s failed(%s) %s\n' "$target" c-environment "$status" "$(digest "$program")"
            cat "$program.out"
            return 1
        fi
    fi
    printf '%s %s passed %s\n' "$target" "$name" "$(digest "$program")"
    passed="$passed $target/$name"
}

passed=
cd "$here/programs"
# The Windows driver can spell its compiler-rt resource paths either way.
# The bundled runtime must replace Clang's implicit archive in both cases.
if [ "$host_os" = windows ]; then
    for slash in 0 1; do
        LLVM_WINDOWS_PREFER_FORWARD_SLASH=$slash "$tonic" cc -target x86_64-linux-musl \
            -O0 -g -fsanitize=undefined ubsan.c -o "$output/ubsan-slash-$slash"
    done
    cmp "$output/ubsan-slash-0" "$output/ubsan-slash-1"
fi
failed=0
for target in $targets; do
    extension=
    case $target in
    *windows*) extension=.exe ;;
    esac
    "$tonic" cc -target "$target" -O0 -g -fsanitize=undefined ubsan.c -o "$output/ubsan-c-$target$extension"
    check "$target" c "$overflow" "$output/ubsan-c-$target$extension" || failed=1
    case $target in
    *-macos*) ;;
    *) names_runtime_source ubsan "$output/ubsan-c-$target$extension" || failed=1 ;;
    esac
    case $target in
    *-linux-*)
        exports_only_runtime undefined || failed=1
        "$tonic" c++ -target "$target" -O0 -g -fPIE -pie -fsanitize=undefined,vptr ubsan.cpp -o "$output/ubsan-pie-$target"
        check "$target" pie "$downcast" "$output/ubsan-pie-$target" || failed=1
        ;;
    esac
    "$tonic" c++ -target "$target" -O0 -g -fsanitize=undefined,vptr ubsan.cpp -o "$output/ubsan-cxx-$target$extension"
    check "$target" cxx "$downcast" "$output/ubsan-cxx-$target$extension" || failed=1
done
wanted="c cxx"
if [ "$host_os" = linux ]; then wanted="$wanted pie"; fi
require_native "$passed" $wanted || failed=1
exit $failed
