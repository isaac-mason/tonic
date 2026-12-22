#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

names=
for minor in 32 33 34; do
    for name in crt1.o Scrt1.o libc_nonshared.a; do
        names="$names glibc-2.$minor/$name"
    done
done
set -- cc "$hello_source"

cold_links hello 2 "$names" "$@" -target x86_64-linux-gnu.2.32

for arch in x86_64 aarch64; do
    for minor in 32 33 34; do
        target=$arch-linux-gnu.2.$minor
        if [ "$target" != x86_64-linux-gnu.2.32 ]; then
            cached_link "$target" "$@" -target "$target"
            expect_pieces "$target" 2 0 $names
        fi
        cached_link "$target-pie" "$@" -target "$target" -fPIE -pie
        expect_pieces "$target-pie" 1 1 $names
        expect_pieces "$target-pie" 1 0 "glibc-2.$minor/Scrt1.o"
    done
done
echo "links: every glibc with its own start files builds each piece once on each machine"

printf '\n/* cache-glibc source change */\n' >> "$install/lib/libc/glibc/stdlib/atexit.c"
cached_link edited "$@" -target x86_64-linux-gnu.2.32
expect_pieces edited 1 1 $names
expect_pieces edited 1 0 glibc-2.32/libc_nonshared.a
echo "edited: a change to atexit.c rebuilds libc_nonshared.a"

move_install
moved_link edited "$names" "$@" -target x86_64-linux-gnu.2.32
echo "cache-glibc: PASS"
