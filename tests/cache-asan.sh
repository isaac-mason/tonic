#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

names="libclang_rt.asan_static.a libclang_rt.asan.a libclang_rt.asan_osx_dynamic.dylib"
set -- cc -O0 -fsanitize=address "$programs/asan.c"

cached_link linux "$@" -Wl,-s -target x86_64-linux-musl
expect_pieces linux 2 0 $names
printf '\n// cache-asan source change\n' >> "$install/lib/llvm/compiler-rt/lib/asan/asan_rtl.cpp"
cached_link edited "$@" -Wl,-s -target x86_64-linux-musl
expect_pieces edited 1 1 $names
expect_pieces edited 1 0 libclang_rt.asan.a
same_program linux edited
echo "edited: a comment in asan_rtl.cpp rebuilds libclang_rt.asan.a and makes the same program"

cold_links darwin 1 "$names" "$@" -target aarch64-macos

move_install
moved_link edited "$names" "$@" -Wl,-s -target x86_64-linux-musl
moved_link darwin "$names" "$@" -target aarch64-macos
echo "cache-asan: PASS"
