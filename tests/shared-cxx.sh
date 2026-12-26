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
    linux) set -- "$host_arch-linux-gnu" "$host_arch-linux-gnu.2.17" "$host_arch-linux-musl" "$host_arch-freebsd" ;;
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
    "$tonic" ar t "$path" > listing || fail "$1 cannot be listed"
    [ -s listing ] || fail "$1 has no members"
    tr -d '\r' < listing
}

# Every copy of the runtime comes from an archive. The map of the link names it, but on Windows it names only the members.
one_copy() {
    [ -s "$1.map" ] || fail "$1 has no map"
    case $target in
    *windows*)
        members libmingw32.a > system-members
        : > runtime-members
        members libc++.a >> runtime-members
        members libc++abi.a >> runtime-members
        members libunwind.a >> runtime-members
        sort -u system-members > system
        sort -u runtime-members | comm -23 - system > runtime
        grep -oE '[^ /\\]+\.o:\(' "$1.map" | sed 's/:($//' | sort -u > linked
        grep -E '^(dll)?crt2\.o$' linked > /dev/null || fail "the map of $1 names no objects"
        copies=$(comm -12 runtime linked)
        ;;
    *) copies=$(grep -oE '(libc\+\+|libc\+\+abi|libunwind)\.a' "$1.map" | sort -u) ;;
    esac
    if [ -n "$copies" ]; then
        echo "$copies" >&2
        fail "$1 holds its own copy of the runtime"
    fi
}

map() {
    case $target in
    *macos*) echo "-Wl,-map,$1.map" ;;
    *) echo "-Wl,-Map=$1.map" ;;
    esac
}

# A C program with cleanups or a backtrace uses the unwinder too, and so do the sanitizers.
link_others() {
    beside=
    # shellcheck disable=SC2016
    case $target in
    *macos*) beside=-Wl,-rpath,@loader_path ;;
    *gnu*) beside='-Wl,-rpath,$ORIGIN' ;;
    esac
    "$tonic" cc -target "$target" -shared-libgcc -fexceptions -O2 "$source/main.c" "$1" ${beside:+"$beside"} "$(map "c$extension")" -o "c$extension"
    one_copy "c$extension"
    case $target in
    *bsd*) return ;;
    esac
    link -fsanitize=undefined "$source/main.cpp" "$1" "$(map "sanitized$extension")" -o "sanitized$extension"
    one_copy "sanitized$extension"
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
    link -fPIC -shared -DBUILD_LIBRARY "$source/library.cpp" -Wl,-soname,libboundary.so "$(map libboundary.so)" -o libboundary.so
    one_copy libboundary.so
    link "$source/main.cpp" ./libboundary.so "$(map program)" -o program
    one_copy program
    link_others ./libboundary.so
    readelf -d c > needs
    grep -F "$unwinder" needs > /dev/null || fail "a C program does not need the shared unwinder"
    if grep -F '[libc++_shared.so]' needs; then fail "a C program needs libc++_shared.so"; fi
    case $target in
    *musl)
        "$tonic" cc -target "$target" -shared-libgcc -unwindlib=none -fsanitize=undefined "$source/main.c" ./libboundary.so -o runtime-only
        readelf -d runtime-only > needs
        grep -F "$unwinder" needs > /dev/null || fail "UBSan alone does not need the shared unwinder"
        grep -F '[$ORIGIN]' needs > /dev/null || fail "UBSan alone does not look beside itself"
        ;;
    esac
    images="libboundary.so program"
    if [ -f sanitized ]; then images="$images sanitized"; fi
    for file in $images; do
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
    *) refuse -static-libgcc "needs the shared unwinder" ;;
    esac
}

check_macho() {
    copy_library libc++_shared.dylib
    if [ "$host_os" = macos ]; then
        nm=nm
        name() { otool -D "$1"; }
        needs() { otool -L "$1"; }
    else
        PATH=$PATH:/usr/lib/llvm-18/bin
        nm=llvm-nm
        name() { llvm-objdump --macho --dylib-id "$1"; }
        needs() { llvm-objdump --macho --dylibs-used "$1"; }
    fi
    $nm -gU libc++_shared.dylib > exports
    name libc++_shared.dylib > install-name
    grep -Fx '@rpath/libc++_shared.dylib' install-name || fail "wrong shared install name"
    link -shared -DBUILD_LIBRARY "$source/library.cpp" -Wl,-install_name,@rpath/libboundary.dylib "$(map libboundary.dylib)" -o libboundary.dylib
    one_copy libboundary.dylib
    link "$source/main.cpp" ./libboundary.dylib "$(map program)" -o program
    one_copy program
    link_others ./libboundary.dylib
    for file in libboundary.dylib program sanitized; do
        needs "$file" > needs
        grep -F '@rpath/libc++_shared.dylib' needs > /dev/null || fail "$file does not need libc++_shared.dylib"
        $nm "$file" > symbols
        if grep -E ' [Tt] ___cxa_(throw|begin_catch)$' symbols; then
            fail "private exception runtime in $file"
        fi
    done
}

check_coff() {
    export LC_ALL=C
    copy_library libc++.dll
    copy_library libunwind.dll
    llvm-readobj --coff-exports libc++.dll libunwind.dll > exports
    llvm-readobj --coff-imports libc++.dll > needs
    grep 'Name: libunwind.dll' needs > /dev/null || fail "libc++.dll does not need libunwind.dll"
    link -shared -DBUILD_LIBRARY "$source/library.cpp" -Wl,--out-implib,libboundary.dll.a "$(map boundary.dll)" -o boundary.dll
    one_copy boundary.dll
    link "$source/main.cpp" ./libboundary.dll.a "$(map program.exe)" -o program.exe
    one_copy program.exe
    link_others ./libboundary.dll.a
    llvm-readobj --coff-imports c.exe > needs
    grep 'Name: libunwind.dll' needs > /dev/null || fail "a C program does not need libunwind.dll"
    for file in boundary.dll program.exe sanitized.exe; do
        llvm-readobj --coff-imports "$file" > needs
        grep 'Name: libc++.dll' needs > /dev/null || fail "$file does not need libc++.dll"
    done
}

run_cases() {
    failed=0
    actual=$("./c$extension" | tr -d '\r') || true
    echo "$target $actual"
    if [ "$actual" != "c ok" ]; then failed=1; fi
    for form in together program sanitized; do
        for name in derived standard number text reverse type cast rethrow current uncaught category output thread tls registered locale; do
            expected="$name ok"
            case $name-$target in
            output-*) expected="library 2a $expected" ;;
            registered-*macos* | registered-*windows*) expected="registered skipped" ;;
            esac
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
