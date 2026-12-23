#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
python=$(command -v python3 || command -v python)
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

{
    echo 'int g(int); int f(int x) {'
    awk 'BEGIN { for (i = 0; i < 250; i++) print "if (g(" i ")) { x += g(x);"; for (i = 0; i < 250; i++) print "}" }'
    echo 'return x; }'
} > nested.c
"$tonic" cc -target x86_64-linux-gnu -O2 -flto=thin -c nested.c -o nested.o
code=0
"$tonic" cc -target x86_64-linux-gnu -O2 -flto=thin -Wl,--thinlto-jobs=2 -nostdlib -shared nested.o -o nested.so || code=$?
if [ "$code" -ne 0 ]; then
    echo "frontend: a deep function in a ThinLTO link: exit $code" >&2
    exit 1
fi
if [ "$host_os" = linux ]; then
    stack=$("$python" -B - "$tonic" <<'EOF'
import struct
import sys

with open(sys.argv[1], "rb") as file:
    header = file.read(64)
    table, = struct.unpack_from("<Q", header, 32)
    size, count = struct.unpack_from("<2H", header, 54)
    file.seek(table)
    segments = file.read(size * count)
for index in range(count):
    segment = struct.unpack_from("<2I6Q", segments, size * index)
    if segment[0] == 0x6474E551:
        print(segment[6])
EOF
)
    if [ "$stack" != 16777216 ]; then
        echo "frontend: tonic asks for a stack of $stack bytes, not 16777216" >&2
        exit 1
    fi
fi

minimum() {
    arch=$1
    expected=$2
    shift 2
    "$tonic" cc "$@" -S -emit-llvm "with spaces/input.c" -DVALUE=42 -o minimum.ll 2> minimum.log
    grep -Eq "^target triple = \"[^\"]*-apple-macosx?$expected\"" minimum.ll || {
        echo "expected macOS $expected for $*" >&2
        grep '^target triple' minimum.ll >&2
        exit 1
    }
    "$tonic" cc "$@" -### minimum.o 2> trace
    grep -Fq "\"-platform_version\" \"macos\" \"$expected\"" trace
    "$tonic" cc "$@" main.c -o program 2> link.log
    "$tonic" cc "$@" -shared main.c -o library 2> link.log
    for output in program library; do
        image=$("$python" -B "$here/image.py" "$output" 2>&1) || true
        if [ "$image" != "macho $arch minos=$expected" ]; then
            echo "expected macOS $expected for $* $output, not $image" >&2
            exit 1
        fi
    done
}
rejects() {
    expected=$1
    shift
    if "$tonic" cc "$@" -c main.c -o rejected.o 2> rejected.log; then
        echo "accepted $*" >&2
        exit 1
    fi
    grep -Fq -- "$expected" rejected.log
}
unset MACOSX_DEPLOYMENT_TARGET
: > minimum.o
echo 'int main(void) { return 0; }' > main.c
for arch in x86_64 aarch64; do
    minimum "$arch" 15.0.0 -target "$arch-macos"
    minimum "$arch" 12.3.0 -target "$arch-macos.12.3"
    for option in -mmacos-version-min -mmacosx-version-min; do
        minimum "$arch" 11.0.0 -target "$arch-macos" "$option=11.0"
        test ! -s minimum.log
        minimum "$arch" 12.0.0 -target "$arch-macos.12.0" "$option=11.0"
        grep -Fq 'overriding' minimum.log
    done
    rejects "cannot specify '-mtargetos=macos13.0' along with '-target" -target "$arch-macos" -mtargetos=macos13.0
    export MACOSX_DEPLOYMENT_TARGET=12.0
    minimum "$arch" 15.0.0 -target "$arch-macos"
    minimum "$arch" 11.0.0 -target "$arch-macos" -mmacosx-version-min=11.0
    minimum "$arch" 13.0.0 -target "$arch-macos.13.0"
    unset MACOSX_DEPLOYMENT_TARGET
done
if [ "$host_os" = macos ]; then
    minimum "$host_arch" 13.0.0 -mtargetos=macos13.0
    minimum "$host_arch" 11.0.0 -mmacosx-version-min=11.0
    rejects "along with '-mtargetos=macos13.0'" -mtargetos=macos13.0 -mmacosx-version-min=11.0
    export MACOSX_DEPLOYMENT_TARGET=12.0 IPHONEOS_DEPLOYMENT_TARGET=17.0 TVOS_DEPLOYMENT_TARGET=17.0
    minimum "$host_arch" 12.0.0
    minimum "$host_arch" 11.0.0 -mmacosx-version-min=11.0
    minimum "$host_arch" 13.0.0 -mtargetos=macos13.0
    export MACOSX_DEPLOYMENT_TARGET=latest
    rejects "invalid version number in 'MACOSX_DEPLOYMENT_TARGET="
    unset MACOSX_DEPLOYMENT_TARGET IPHONEOS_DEPLOYMENT_TARGET TVOS_DEPLOYMENT_TARGET
fi
