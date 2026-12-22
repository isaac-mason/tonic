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

# An explicit MinGW sysroot skips Clang's search for a host GCC on PATH.
for arch in x86_64 aarch64; do
    "$tonic" cc -target "$arch-windows-gnu" -### -c "with spaces/input.c" 2> trace
    grep -Eq '"-isysroot" "[^"]+/lib"' trace
    "$tonic" cc -target "$arch-windows-gnu" --sysroot=custom -### -c "with spaces/input.c" 2> trace
    grep -Fq '"-isysroot" "custom"' trace
done

# clang/test/SemaTemplate/instantiation-depth-default.cpp. Reaching Clang's
# template depth limit must produce a diagnostic before the host stack runs out.
cat > deep.cpp <<'EOF'
template<int N, typename T> struct X : X<N+1, T*> {};
X<0, int> x;
EOF
code=0
"$tonic" c++ -target x86_64-windows-gnu -fsyntax-only -ftemplate-backtrace-limit=2 deep.cpp 2> deep.log || code=$?
if [ "$code" -ne 1 ] || ! grep -Fq 'recursive template instantiation exceeded maximum depth of 1024' deep.log; then
    echo "expected a template depth diagnostic, compiler exited $code" >&2
    cat deep.log >&2
    exit 1
fi

minimum() {
    target=$1
    expected=$2
    shift 2
    "$tonic" cc -target "$target" "$@" -S -emit-llvm "with spaces/input.c" -DVALUE=42 -o minimum.ll 2> minimum.log
    grep -Eq "^target triple = \"[^\"]*-apple-macosx?$expected\"" minimum.ll || {
        echo "expected macOS $expected for $target $*" >&2
        grep '^target triple' minimum.ll >&2
        exit 1
    }
    "$tonic" cc -target "$target" "$@" -### minimum.o 2> trace
    grep -Fq "\"-platform_version\" \"macos\" \"$expected\"" trace
}
: > minimum.o
for arch in x86_64 aarch64; do
    minimum "$arch-macos" 15.0.0
    for option in -mmacos-version-min -mmacosx-version-min; do
        minimum "$arch-macos" 11.0.0 "$option=11.0"
        test ! -s minimum.log
        minimum "$arch-macos.12.0" 12.0.0 "$option=11.0"
        grep -Fq 'overriding' minimum.log
    done
done
