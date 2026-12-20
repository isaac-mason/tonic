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

printf '%s\n' '--version' > version.rsp
"$tonic" --version > version.txt
for compiler in cc c++; do
    "$tonic" "$compiler" @version.rsp > expanded.txt
    cmp version.txt expanded.txt
    printf '%s\n' '-cc1 @cc1.rsp' > driver.rsp
    rm -f cc1.o
    "$tonic" "$compiler" @driver.rsp
    test -s cc1.o
done
printf '%s\n' '-cc1as @asm.rsp' > driver.rsp
rm asm.o
"$tonic" @driver.rsp
test -s asm.o

printf '%s\n' '-DFLAG=ab\cd' > quoting.rsp
for mode in --rsp-quoting=windows --rsp-quoting=posix --driver-mode=cl --driver-mode=gcc; do
    "$tonic" cc -target x86_64-linux-musl "$mode" @quoting.rsp -### -c "with spaces/input.c" 2> trace
    case $mode in
        --rsp-quoting=windows|--driver-mode=cl) grep -Fq 'FLAG=ab\\cd' trace ;;
        *) grep -Fq 'FLAG=abcd' trace ;;
    esac
done
