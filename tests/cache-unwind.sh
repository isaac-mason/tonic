#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

set -- cc "$hello_source" -lunwind

cold_links gnu 1 libunwind.a "$@" -target x86_64-linux-gnu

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
