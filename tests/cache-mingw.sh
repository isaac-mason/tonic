#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

names="crt2.o dllcrt2.o libmingw32.a"

cold_links exe 2 "$names" cc -target x86_64-windows-gnu "$hello_source"
cached_link exe-aarch64 cc -target aarch64-windows-gnu "$hello_source"
expect_pieces exe-aarch64 2 0 $names
for arch in x86_64 aarch64; do
    cached_link "dll-$arch" cc -target "$arch-windows-gnu" -shared "$programs/library.c"
    expect_pieces "dll-$arch" 1 1 $names
    expect_pieces "dll-$arch" 1 0 dllcrt2.o
done
echo "links: a program and a library on each machine build crt2.o, dllcrt2.o and libmingw32.a once"

printf '\n/* cache-mingw source change */\n' >> "$install/lib/libc/mingw/crt/crtexe.c"
cached_link edited cc -target x86_64-windows-gnu "$hello_source"
expect_pieces edited 1 1 $names
expect_pieces edited 1 0 crt2.o
echo "edited: a change to crtexe.c rebuilds crt2.o"

move_install
moved_link edited "$names" cc -target x86_64-windows-gnu "$hello_source"
echo "cache-mingw: PASS"
