#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
programs=$(cd "$(dirname "$0")/programs" && pwd)
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd)
targets=${TONIC_UBSAN_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos aarch64-macos.11.0 x86_64-windows-gnu aarch64-windows-gnu"}
docker_image=${TONIC_UBSAN_IMAGE:-ubuntu:24.04}
overflow="runtime error: signed integer overflow: 2147483647 + 1 cannot be represented in type 'int'"
downcast="runtime error: downcast of address"

run_on() {
    target=$1
    program=$2
    case $target in
    aarch64-macos*)
        [ "$(uname -s)-$(uname -m)" = Darwin-arm64 ] || return 77
        "$program"
        ;;
    x86_64-macos)
        [ "$(uname -s)" = Darwin ] || return 77
        arch -x86_64 "$program"
        ;;
    x86_64-linux*)
        docker run --rm --platform linux/amd64 -v "$output:$output" "$docker_image" "$program"
        ;;
    aarch64-linux*)
        docker run --rm --platform linux/arm64 -v "$output:$output" "$docker_image" "$program"
        ;;
    *) return 77 ;;
    esac
}

check() {
    target=$1
    name=$2
    expected=$3
    program=$4
    status=0
    run_on "$target" "$program" > "$program.out" 2>&1 || status=$?
    if [ $status -eq 77 ]; then
        printf '%s %s built\n' "$target" "$name"
        return 0
    fi
    if [ $status -eq 0 ] || ! grep -q "$expected" "$program.out" || grep -q '^after$' "$program.out"; then
        printf '%s %s failed(%s)\n' "$target" "$name" "$status"
        cat "$program.out"
        return 1
    fi
    printf '%s %s passed\n' "$target" "$name"
}

failed=0
for target in $targets; do
    extension=
    case $target in
    *windows*) extension=.exe ;;
    esac
    "$tonic" cc -target "$target" -O0 -g -fsanitize=undefined "$programs/ubsan.c" -o "$output/ubsan-c-$target$extension"
    check "$target" c "$overflow" "$output/ubsan-c-$target$extension" || failed=1
    "$tonic" c++ -target "$target" -O0 -g -fsanitize=undefined,vptr "$programs/ubsan.cpp" -o "$output/ubsan-cxx-$target$extension"
    check "$target" cxx "$downcast" "$output/ubsan-cxx-$target$extension" || failed=1
done
exit $failed
