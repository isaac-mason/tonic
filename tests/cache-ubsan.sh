#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

names="libclang_rt.ubsan_standalone.a libclang_rt.ubsan_standalone_cxx.a"
set -- cc -target x86_64-linux-musl -O0 -fsanitize=undefined "$programs/ubsan.c"

cached_link trap "$@" -fsanitize-trap=undefined
expect_pieces trap 0 0 $names
echo "trap: a link that only traps needs no runtime"

cold_links linux 1 "$names" "$@"

printf '\n// cache-ubsan source change\n' >> "$install/lib/llvm/compiler-rt/lib/ubsan/ubsan_monitor.cpp"
cached_link edited "$@"
expect_pieces edited 1 0 $names
echo "edited: a change to ubsan_monitor.cpp rebuilds libclang_rt.ubsan_standalone.a"

move_install
moved_link edited "$names" "$@"
echo "cache-ubsan: PASS"
