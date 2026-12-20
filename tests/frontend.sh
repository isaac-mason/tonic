#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

mkdir "with spaces"
echo 'int value(void) { return VALUE; }' > "with spaces/input.c"
printf '%s\n' '-triple x86_64-unknown-linux-musl -emit-obj -DVALUE=42 "with spaces/input.c" -o cc1.o' > cc1.rsp
"$tonic" -cc1 @cc1.rsp
test -s cc1.o
echo '.text' > empty.s
printf '%s\n' '-triple x86_64-unknown-linux-musl -filetype obj empty.s -o asm.o' > asm.rsp
"$tonic" -cc1as @asm.rsp
test -s asm.o
