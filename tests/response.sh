#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

mkdir "with spaces"
echo 'int value(void) { return VALUE; }' > "with spaces/input.c"
echo 'template<int N> int f() { return N; } int value() { return f<VALUE>(); }' > "with spaces/input.cpp"
printf '%s\n' '-target x86_64-linux-musl -O2 -DVALUE=42' > flags.rsp
for compiler in cc c++; do
    case $compiler in cc) ext=c ;; c++) ext=cpp ;; esac
    input="with spaces/input.$ext"
    "$tonic" "$compiler" -target x86_64-linux-musl -O2 -DVALUE=42 -c "$input" -o expected.o
    printf '@flags.rsp -c "%s" -o "with spaces/output.o"\n' "$input" > "compile arguments.rsp"
    "$tonic" "$compiler" "@compile arguments.rsp"
    cmp expected.o "with spaces/output.o"
    rm expected.o "with spaces/output.o"
done

printf '%s\n' '-triple x86_64-unknown-linux-musl -emit-obj -DVALUE=42 "with spaces/input.c" -o cc1.o' > cc1.rsp
"$tonic" -cc1 @cc1.rsp
test -s cc1.o
echo '.text' > empty.s
printf '%s\n' '-triple x86_64-unknown-linux-musl -filetype obj empty.s -o asm.o' > asm.rsp
"$tonic" -cc1as @asm.rsp
test -s asm.o
