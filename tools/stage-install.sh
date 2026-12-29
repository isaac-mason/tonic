#!/bin/sh
set -eu

if [ "$#" -ne 4 ] && { [ "$#" -ne 2 ] || [ "$1" != --list ]; }; then
    echo "usage: $0 <repo> <install> <llvm-source> <llvm-install> | $0 --list <repo>" >&2
    exit 2
fi

headers="any-linux-any any-windows-any generic-glibc generic-musl aarch64-linux-any aarch64-linux-gnu aarch64-linux-musl arm-linux-any arm-linux-gnu arm-linux-musl hexagon-linux-any hexagon-linux-musl loongarch-linux-any loongarch-linux-gnu loongarch64-linux-musl mips-linux-any mips-linux-gnu mips-linux-musl mips64-linux-musl mips64-linux-musln32 powerpc-linux-any powerpc-linux-gnu powerpc-linux-musl powerpc64-linux-musl riscv-linux-any riscv-linux-gnu riscv32-linux-musl riscv64-linux-musl s390x-linux-any s390x-linux-gnu s390x-linux-musl sparc-linux-any sparc-linux-gnu x86-linux-any x86-linux-gnu x86-linux-musl x86_64-linux-musl x86_64-linux-muslx32 aarch64-freebsd-none arm-freebsd-none generic-freebsd powerpc64-freebsd-none riscv64-freebsd-none x86_64-freebsd-none aarch64-netbsd-none arm-netbsd-none generic-netbsd mips-netbsd-none powerpc-netbsd-none riscv32-netbsd-none riscv64-netbsd-none sparc-netbsd-none sparc64-netbsd-none x86-netbsd-none x86_64-netbsd-none aarch64-openbsd-none arm-openbsd-none generic-openbsd mips64-openbsd-none powerpc-openbsd-none powerpc64-openbsd-none riscv64-openbsd-none sparc64-openbsd-none x86-openbsd-none x86_64-openbsd-none"
mingw="def-include lib-common lib64 merged-import-libs.txt"

if [ "$1" = --list ]; then
    root=$(cd "$2" && pwd)
    if [ -d "$root/lib/libc/mingw/libarm64" ]; then mingw="$mingw libarm64"; fi
    {
        printf '%s\n' tools/stage-install.sh tools/config_site.cmake tools/libcxx_modules.cmake tools/stage-pieces.sh tools/licence_files.sh
        printf '%s\n' tools/pieces LICENSE NOTICES lib/libc/bionic lib/libc/darwin/usr lib/libc/darwin/libSystem.tbd lib/libc/glibc/abilists
        printf '%s\n' lib/libc/darwin/libSystem.ios.tbd lib/libc/darwin/libSystem.ios-simulator.tbd
        printf 'lib/libc/include/%s\n' $headers
        printf 'lib/libc/mingw/%s\n' $mingw
        awk '$1 !~ /^llvm:/ { print $1 }' "$root"/tools/pieces/*.inputs
        sh "$root/tools/licence_files.sh" | grep '^lib/libc/'
    } | LC_ALL=C sort -u
    exit 0
fi

root=$(cd "$1" && pwd)
output=$(cd "$2" && pwd)
llvm_source=$(cd "$3" && pwd)
llvm_install=$(cd "$4" && pwd)

rm -rf "$output/lib"
mkdir -p "$output/lib"
resource_include=$(find "$llvm_install/lib/clang" -type d -name include | head -n 1)
cp -R "$resource_include" "$output/lib/include"

mkdir -p "$output/lib/libcxx" "$output/lib/libcxxabi"
cp -R "$llvm_source/libcxx/include" "$output/lib/libcxx/include"
cp -R "$llvm_source/libcxxabi/include" "$output/lib/libcxxabi/include"
find "$output/lib/libcxx" "$output/lib/libcxxabi" \( -name CMakeLists.txt -o -name '*.in' \) -delete
cp "$llvm_source/libcxx/vendor/llvm/default_assertion_handler.in" "$output/lib/libcxx/include/__assertion_handler"
cmake -DLLVM_SOURCE="$llvm_source" -DOUTPUT="$output/lib/libcxx/include/__config_site" -P "$root/tools/config_site.cmake"
cmake -DLLVM_SOURCE="$llvm_source" -DOUTPUT="$output/lib/libcxx" -P "$root/tools/libcxx_modules.cmake"

libc_source=$root/lib/libc
libc_output=$output/lib/libc
mkdir -p "$libc_output/include" "$libc_output/darwin" "$libc_output/glibc" "$libc_output/mingw" "$libc_output/musl"
for directory in $headers; do
    cp -R "$libc_source/include/$directory" "$libc_output/include/$directory"
done
cp "$libc_source/darwin/libSystem.ios.tbd" "$libc_source/darwin/libSystem.ios-simulator.tbd" "$libc_output/darwin/"
cp -R "$libc_source/bionic" "$libc_output/bionic"
cp -R "$libc_source/darwin/usr" "$libc_output/darwin/usr"
cp "$libc_source/darwin/libSystem.tbd" "$libc_output/darwin/libSystem.tbd"
cp "$libc_source/glibc/abilists" "$libc_output/glibc/abilists"
sh "$root/tools/stage-pieces.sh" "$root" "$output/lib" "$llvm_source"
licences=$(sh "$root/tools/licence_files.sh")
for licence in $licences; do
    case $licence in
    lib/libc/*)
        mkdir -p "$output/${licence%/*}"
        cp "$root/$licence" "$output/$licence"
        ;;
    esac
done
cp "$root/LICENSE" "$root/NOTICES" "$output/"
if [ -d "$libc_source/mingw/libarm64" ]; then mingw="$mingw libarm64"; fi
for entry in $mingw; do
    cp -R "$libc_source/mingw/$entry" "$libc_output/mingw/$entry"
done
mkdir -p "$libc_output/bionic/empty"
for library in pthread rt; do
    printf '!<arch>\n' > "$libc_output/bionic/empty/lib$library.a"
done
for library in c m rt pthread util resolv dl crypt xnet; do
    for libc in musl glibc; do
        case $libc-$library in glibc-crypt | glibc-xnet) continue ;; esac
        mkdir -p "$libc_output/$libc/empty"
        printf '!<arch>\n' > "$libc_output/$libc/empty/lib$library.a"
    done
done
