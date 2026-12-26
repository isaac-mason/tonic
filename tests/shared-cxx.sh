#!/bin/sh
set -eu

if [ "$#" -lt 2 ]; then
    echo "usage: $0 TONIC OUTPUT [TARGET...]" >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
mkdir -p "$2"
output=$(cd "$2" && pwd)
option=$(cat "$here/shared-cxx/option.txt")
source=$here/shared-cxx
shift 2
if [ "$#" -eq 0 ]; then
    case $host_os in
    linux) set -- "$host_arch-linux-gnu" "$host_arch-linux-gnu.2.17" "$host_arch-linux-musl" ;;
    windows) set -- "$host_arch-windows-gnu" ;;
    macos) set -- "$host_arch-macos" ;;
    esac
fi

fail() {
    echo "shared-cxx: $target: $1" >&2
    exit 1
}

copy_library() {
    path=$("$tonic" c++ -target "$target" "-print-file-name=$1" | tr -d '\r')
    if [ "$path" = "$1" ] || [ ! -f "$path" ]; then
        fail "missing piece $1"
    fi
    cp "$path" .
}

link() {
    "$tonic" c++ -target "$target" "$option" -O2 "$@"
}

refuse() {
    if link "$source/main.cpp" "$source/library.cpp" -DBUILD_LIBRARY "$1" -o refused 2> refusal; then
        fail "$1 was accepted"
    fi
    grep -F -e "$option $2" refusal > /dev/null || fail "$1 was refused with: $(cat refusal)"
}

members() {
    path=$("$tonic" c++ -target "$target" "-print-file-name=$1" | tr -d '\r')
    "$tonic" ar t "$path" | tr -d '\r' | sort -u
}

# Every copy of the runtime comes from an archive. The map of the link names it, but on Windows it names only the members.
one_copy() {
    [ -s "$1.map" ] || fail "$1 has no map"
    case $target in
    *windows*)
        members libmingw32.a > system-members
        for archive in libc++.a libc++abi.a libunwind.a; do members "$archive"; done | sort -u | comm -23 - system-members > members
        [ -s members ] || fail "the archives of the runtime have no members"
        grep -oE '[^ /\\]+\.o:\(' "$1.map" | sed 's/:($//' | sort -u > linked
        grep -Fx dllcrt2.o linked > /dev/null || grep -Fx crt2.o linked > /dev/null || fail "the map of $1 names no objects"
        copies=$(comm -12 members linked)
        ;;
    *) copies=$(grep -oE '(libc\+\+|libc\+\+abi|libunwind)\.a' "$1.map" | sort -u) ;;
    esac
    if [ -n "$copies" ]; then
        echo "$copies" >&2
        fail "$1 holds its own copy of the runtime"
    fi
}

check_elf() {
    export LC_ALL=C
    copy_library libc++_shared.so
    unwinder='Shared library: [libunwind.so.1]'
    case $target in
    *gnu*) unwinder='Shared library: [libgcc_s.so.1]' ;;
    *)
        copy_library libunwind.so.1
        readelf -d libunwind.so.1 | grep -F 'Library soname: [libunwind.so.1]' || fail "wrong soname of the unwinder"
        ;;
    esac
    readelf -d libc++_shared.so > dynamic
    grep -F 'Library soname: [libc++_shared.so]' dynamic || fail "wrong shared soname"
    readelf --dyn-syms -W libc++_shared.so > exports
    readelf -Ws libc++_shared.so > symbols
    if grep -E ' [0-9]+ _Unwind_' symbols; then
        fail "libc++_shared.so holds an unwinder"
    fi
    grep -E ' DEFAULT +[0-9]+ __cxa_throw$' exports || fail "hidden exception interface"
    grep -F "$unwinder" dynamic || fail "wrong unwinder"
    link -fPIC -shared -DBUILD_LIBRARY "$source/library.cpp" -Wl,-soname,libboundary.so,-Map=libboundary.so.map -o libboundary.so
    link "$source/main.cpp" ./libboundary.so -Wl,-Map=program.map -o program
    for file in libboundary.so program; do
        one_copy "$file"
        readelf -Ws "$file" > symbols
        if grep -E ' [0-9]+ __cxa_(throw|begin_catch)$' symbols; then
            fail "private exception runtime in $file"
        fi
        readelf -d "$file" > needs
        grep -F '[libc++_shared.so]' needs > /dev/null || fail "$file does not need libc++_shared.so"
        grep -F "$unwinder" needs > /dev/null || fail "$file does not need the shared unwinder"
        grep -F '[$ORIGIN]' needs > /dev/null || fail "$file does not look beside itself"
    done
    refuse -static "cannot be used with -static"
    refuse -fsanitize=thread "cannot be used with -fsanitize=thread"
    case $target in
    *gnu*) refuse -static-libgcc "needs the system's libgcc_s.so.1" ;;
    esac
}

check_macho() {
    copy_library libc++_shared.dylib
    if [ "$host_os" = macos ]; then
        nm -gU libc++_shared.dylib > exports
        otool -D libc++_shared.dylib > install-name
    else
        PATH=$PATH:/usr/lib/llvm-18/bin
        llvm-nm -gU libc++_shared.dylib > exports
        llvm-objdump --macho --dylib-id libc++_shared.dylib > install-name
    fi
    grep -Fx '@rpath/libc++_shared.dylib' install-name || fail "wrong shared install name"
    link -shared -DBUILD_LIBRARY "$source/library.cpp" -Wl,-install_name,@rpath/libboundary.dylib,-map,libboundary.dylib.map -o libboundary.dylib
    link "$source/main.cpp" ./libboundary.dylib -Wl,-map,program.map -o program
    one_copy libboundary.dylib
    one_copy program
    if [ "$host_os" = macos ]; then
        for file in libboundary.dylib program; do
            otool -L "$file" > needs
            grep -F '@rpath/libc++_shared.dylib' needs > /dev/null || fail "$file does not need libc++_shared.dylib"
            if nm "$file" | grep -E ' [Tt] ___cxa_(throw|begin_catch)$'; then
                fail "private exception runtime in $file"
            fi
        done
    fi
}

check_coff() {
    export LC_ALL=C
    copy_library libc++.dll
    copy_library libunwind.dll
    llvm-readobj --coff-exports libc++.dll libunwind.dll > exports
    llvm-readobj --coff-imports libc++.dll > needs
    grep 'Name: libunwind.dll' needs > /dev/null || fail "libc++.dll does not need libunwind.dll"
    link -shared -DBUILD_LIBRARY "$source/library.cpp" -Wl,--out-implib,libboundary.dll.a,-Map=boundary.dll.map -o boundary.dll
    link "$source/main.cpp" ./libboundary.dll.a -Wl,-Map=program.exe.map -o program.exe
    for file in boundary.dll program.exe; do
        one_copy "$file"
        llvm-readobj --coff-imports "$file" > needs
        grep 'Name: libc++.dll' needs > /dev/null || fail "$file does not need libc++.dll"
    done
}

run_cases() {
    failed=0
    for form in together program; do
        for name in derived standard number text reverse type cast rethrow current uncaught category output thread tls registered locale; do
            expected="$name ok"
            if [ "$name" = output ]; then expected="library 2a $expected"; fi
            status=0
            "./$form$extension" "$name" > result 2>&1 || status=$?
            actual=$(tr -d '\r' < result)
            if [ "$status" -ne 0 ] || [ "$actual" != "$expected" ]; then
                echo "$target $form $name failed ($status) $actual"
                failed=1
            else
                echo "$target $form $actual"
            fi
        done
    done
    return "$failed"
}

check() (
    target=$1
    mkdir -p "$output/$target"
    cd "$output/$target"
    extension=
    case $target in
    *macos*) check_macho ;;
    *windows*)
        extension=.exe
        check_coff
        ;;
    *) check_elf ;;
    esac
    grep -E ' _?__cxa_throw$' exports
    grep -E ' _?__dynamic_cast$' exports
    grep '4coutE' exports
    link -DBUILD_LIBRARY "$source/main.cpp" "$source/library.cpp" -o "together$extension"
    link -DBUILD_LIBRARY "$source/main.cpp" "$source/library.cpp" -static-libstdc++ -o "static$extension"
    if grep -aE 'libc\+\+(_shared|\.dll)' "static$extension" > /dev/null; then
        fail "a later -static-libstdc++ did not win"
    fi
    echo "linked $target"
    case $target in
    "$host_arch-$host_os"*) run_cases ;;
    esac
)

for target in "$@"; do
    check "$target"
done
