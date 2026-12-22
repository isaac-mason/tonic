#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

cat > "$scratch/puts.c" <<'SOURCE'
int puts(const char *);
void _start(void) {
    puts("x");
    for (;;) {
    }
}
SOURCE
set -- -nostdlib "$scratch/puts.c" -lc

cold_links gnu 1 libc.so cc -target x86_64-linux-gnu.2.28 "$@"
found=$(cd "$(entry_of gnu libc.so)" && find . -type f | LC_ALL=C sort | tr '\n' ' ')
if [ "$found" != "./libc.so ./libdl.so ./libld.so ./libm.so ./libpthread.so ./libresolv.so ./librt.so ./libutil.so " ]; then
    echo "cache-glibc-stubs: the entry holds $found" >&2
    exit 1
fi
echo "gnu: one entry holds the eight libraries"

printf '\ncache-glibc-stubs abilists change\n' >> "$install/lib/libc/glibc/abilists"
cached_link edited cc -target x86_64-linux-gnu.2.28 "$@"
expect_pieces edited 1 0 libc.so
same_program gnu edited
echo "edited: a change to abilists rebuilds the entry and makes the same program"

move_install
moved_link edited libc.so cc -target x86_64-linux-gnu.2.28 "$@"
check_unwritable_cache x86_64-linux-gnu "failed to build glibc stubs: " "$@"
echo "cache-glibc-stubs: PASS"
