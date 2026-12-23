#!/bin/sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
runner=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
mkdir -p "$3"
output=$(cd "$3" && pwd)
shift 3
if test "$#" = 0; then
    case $host_os in
    linux) set -- "$host_arch-linux-gnu" "$host_arch-linux-musl" ;;
    windows) set -- "$host_arch-windows-gnu" ;;
    macos) set -- "$host_arch-macos" ;;
    *) exit 1 ;;
    esac
fi
piece() {
    path=$("$runner" resolve "$tonic" "$target" "$1")
    again=$("$runner" resolve "$tonic" "$target" "$1")
    if test "$host_os" = windows; then
        path=$(printf '%s' "$path" | tr -d '\r')
        again=$(printf '%s' "$again" | tr -d '\r')
    fi
    test "$path" != "$1" && test -f "$path" || { echo "missing piece $1"; exit 1; }
    test "$again" = "$path"
    printf '%s\n' "$path"
}
copy_piece() {
    path=$(piece "$1") || { echo "$path"; exit 1; }
    cp "$path" .
}
link() {
    "$tonic" c++ -target "$target" -nostdlib++ -unwindlib=none -O2 -fPIC "$@"
}
check() (
    target=$1
    echo "building $target"
    mkdir -p "$output/$target"
    cd "$output/$target"
    src=$here/shared-cxx
    extension=
    dynamic=
    case $target in
    *linux*)
        copy_piece libc++_shared.so
        export LC_ALL=C
        readelf -d libc++_shared.so > dynamic
        grep -F 'Library soname: [libc++_shared.so]' dynamic || { echo "wrong shared soname"; exit 1; }
        readelf --dyn-syms -W libc++_shared.so > exports
        if grep -E ' (GLOBAL|WEAK) +DEFAULT +[0-9]+ _Unwind_' exports; then
            echo "exported unwinder"
            exit 1
        fi
        grep -E ' DEFAULT +[0-9]+ __cxa_throw$' exports || { echo "hidden exception interface"; exit 1; }
        case $target in
        *musl*) unwind=$(piece libunwind.a) ;;
        *) grep -F 'Shared library: [libgcc_s.so.1]' dynamic || { echo "wrong glibc unwinder"; exit 1; }
           unwind=$(piece libgcc_s.so) ;;
        esac
        dynamic=-dynamic
        set -- "$unwind" ./libc++_shared.so '-Wl,-rpath,$ORIGIN'
        link -shared -DBUILD_LIBRARY "$src/library.cpp" "$@" -Wl,-soname,libboundary.so -o libboundary.so
        link -dynamic "$src/main.cpp" ./libboundary.so "$@" -o program
        for file in libboundary.so program; do
            readelf -Ws "$file" > symbols
            if grep -E ' +[0-9]+ __cxa_(throw|begin_catch)$' symbols; then
                echo "private exception runtime in $file"
                exit 1
            fi
        done
        ;;
    *macos)
        copy_piece libc++_shared.dylib
        if test "$host_os" = macos; then
            nm -gU libc++_shared.dylib > exports
            otool -D libc++_shared.dylib > install-name
        else
            if ! command -v llvm-nm >/dev/null; then
                PATH=/usr/lib/llvm-18/bin:$PATH
            fi
            llvm-nm -gU libc++_shared.dylib > exports
            llvm-objdump --macho --dylib-id libc++_shared.dylib > install-name
        fi
        grep -Fx '@rpath/libc++_shared.dylib' install-name || { echo "wrong shared install name"; exit 1; }
        set -- ./libc++_shared.dylib -Wl,-rpath,@executable_path
        link -shared -DBUILD_LIBRARY "$src/library.cpp" "$@" -Wl,-install_name,@rpath/libboundary.dylib -o libboundary.dylib
        link "$src/main.cpp" ./libboundary.dylib "$@" -o program
        ;;
    *windows*)
        extension=.exe
        for file in libc++.dll libunwind.dll libc++.dll.a libunwind.dll.a; do copy_piece "$file"; done
        llvm-readobj --coff-exports libc++.dll libunwind.dll > exports
        set -- ./libc++.dll.a ./libunwind.dll.a
        link -shared -DBUILD_LIBRARY "$src/library.cpp" "$@" -Wl,--out-implib,libboundary.dll.a -o boundary.dll
        link "$src/main.cpp" ./libboundary.dll.a "$@" -o program.exe
        ;;
    *) exit 1 ;;
    esac
    grep -E ' _?__cxa_throw$' exports
    grep -E ' _?__dynamic_cast$' exports
    grep '4coutE' exports
    link $dynamic -DBUILD_LIBRARY "$src/main.cpp" "$src/library.cpp" "$@" -o "together$extension"
    echo "linked $target"
    case $target in
    "$host_arch"-"$host_os"*) "$src/run.sh" "$PWD" "$target" ;;
    esac
)
for target in "$@"; do
    check "$target"
done
