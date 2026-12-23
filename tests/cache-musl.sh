#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

names="crt1.o rcrt1.o Scrt1.o libc.a libc_pic.a libc.so"
set -- cc -O2 "$hello_source"
printf 'Mac OS X\n' > "$install/lib/libc/musl/src/string/._strlen.c"

cold_links static 2 "$names" "$@" -target x86_64-linux-musl

for target in x86_64-linux-musl aarch64-linux-musl; do
    if [ "$target" != x86_64-linux-musl ]; then
        cached_link "$target" "$@" -target "$target"
        expect_pieces "$target" 2 0 $names
    fi
    cached_link "$target-pie" "$@" -target "$target" -fPIE -pie
    expect_pieces "$target-pie" 2 0 $names
    cached_link "$target-dynamic" "$@" -target "$target" -dynamic
    expect_pieces "$target-dynamic" 1 1 $names
    cached_link "$target-dynamic-pie" "$@" -target "$target" -fPIE -pie -dynamic
    expect_pieces "$target-dynamic-pie" 1 1 $names
    for name in $names; do
        if [ -e "$install/lib/$target/$name" ]; then
            echo "cache-musl: a link put $name for $target in the install" >&2
            exit 1
        fi
    done
done
echo "links: every kind of program builds its start file and library once on each machine"

printf '\n/* cache-musl header change */\n' >> "$install/lib/libc/musl/include/stdio.h"
cached_link edited "$@" -target x86_64-linux-musl
expect_pieces edited 2 0 $names
echo "edited: a change to stdio.h rebuilds crt1.o and libc.a"

move_install
moved_link edited "$names" "$@" -target x86_64-linux-musl
echo "cache-musl: PASS"
