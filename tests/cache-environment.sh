#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

fill() {
    export TONIC_GLOBAL_CACHE_DIR=$scratch/$1
    "$tonic" cc -target x86_64-linux-musl -dynamic "$hello_source" -o "$out/$1-dynamic"
    "$tonic" cc -target x86_64-windows-gnu -fsanitize=address "$programs/asan.c" -o "$out/$1-asan.exe"
}

contents() {
    (
        cd "$scratch/$1/o"
        find . -type f ! -path '*/deps/*' | while IFS= read -r file; do
            printf '%s %s\n' "${file#./*/}" "$(digest "$file")"
        done | LC_ALL=C sort
    ) > "$scratch/$1.txt"
    [ -s "$scratch/$1.txt" ]
}

fill clean
(
    export LLD_VERSION="another linker"
    export LINK=-version:9.9
    export _LINK_=-version:9.8
    export SOURCE_DATE_EPOCH=1234567890
    export SYM64_THRESHOLD=1
    fill hostile
)
contents clean
contents hostile
if ! diff "$scratch/clean.txt" "$scratch/hostile.txt" >&2; then
    echo "cache-environment: the environment of the first link changed a cached piece" >&2
    exit 1
fi
echo "case 1: a piece does not depend on the environment that built it"

export TONIC_GLOBAL_CACHE_DIR=$scratch/clean
export SOURCE_DATE_EPOCH=1
for target in x86_64-linux-musl x86_64-windows-gnu; do
    "$tonic" cc -target "$target" -shared "$programs/library.c" -o "$out/plain"
    LLD_VERSION="another linker" LINK=-version:9.9 _LINK_=-version:9.8 \
        "$tonic" cc -target "$target" -shared "$programs/library.c" -o "$out/configured"
    if ! cmp "$out/plain" "$out/configured"; then
        echo "cache-environment: linker variables changed a $target library" >&2
        exit 1
    fi
done
echo "case 2: linker variables do not change a link"
echo "cache-environment: PASS"
