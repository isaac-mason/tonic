#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

set -- cc "$hello_source" -lunwind

cold_links gnu 1 libunwind.a "$@" -target x86_64-linux-gnu
for target in x86_64-linux-gnu aarch64-linux-gnu; do
    library=$(TONIC_GLOBAL_CACHE_DIR=$cache "$tonic" cc -target "$target" -print-file-name=libunwind.a)
    if ! LC_ALL=C grep -q _dl_find_object "$library"; then
        echo "cache-unwind: $target: libunwind.a does not look for _dl_find_object" >&2
        exit 1
    fi
done
echo "gnu: libunwind.a looks for _dl_find_object when it runs"

for target in x86_64-linux-musl aarch64-linux-musl; do
    cached_link "$target" "$@" -target "$target" -dynamic
    expect_pieces "$target" 1 0 libunwind.a
    cached_link "$target-warm" "$@" -target "$target" -dynamic
    expect_pieces "$target-warm" 0 1 libunwind.a
    same_program "$target" "$target-warm"
done
echo "musl: a dynamic program on each machine builds libunwind.a once"

printf '\n// cache-unwind source change\n' >> "$install/lib/llvm/libunwind/src/Unwind-sjlj.c"
cached_link edited "$@" -target x86_64-linux-gnu
expect_pieces edited 1 0 libunwind.a
echo "edited: a change to Unwind-sjlj.c rebuilds libunwind.a"

move_install
moved_link edited libunwind.a "$@" -target x86_64-linux-gnu
echo "cache-unwind: PASS"
