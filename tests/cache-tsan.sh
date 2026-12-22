#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

names="libclang_rt.tsan.a libclang_rt.tsan_cxx.a libclang_rt.tsan_osx_dynamic.dylib"
set -- c++ -O0 -fsanitize=thread "$programs/tsan.cpp"

cached_link linux "$@" -Wl,-s --driver-mode=g++ -target x86_64-linux-musl
expect_pieces linux 2 0 $names
printf '\n// cache-tsan header change\n' >> "$install/lib/llvm/compiler-rt/lib/tsan/rtl/tsan_fd.h"
cached_link edited "$@" -Wl,-s --driver-mode=g++ -target x86_64-linux-musl
expect_pieces edited 1 1 $names
expect_pieces edited 1 0 libclang_rt.tsan.a
same_program linux edited
echo "edited: a comment in tsan_fd.h rebuilds libclang_rt.tsan.a and makes the same program"

cold_links darwin 1 "$names" "$@" -target aarch64-macos
printf '\n// cache-tsan dependency change\n' >> "$install/lib/llvm/libcxx/src/string.cpp"
cached_link darwin "$@" -target aarch64-macos
expect_pieces darwin 1 0 $names
echo "darwin: a change to libc++ rebuilds the library that links it"

move_install
moved_link darwin "$names" "$@" -target aarch64-macos
echo "cache-tsan: PASS"
