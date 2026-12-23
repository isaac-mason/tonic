#!/bin/sh
set -eu
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
runner=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
mkdir -p "$3"
cd "$3"
cat > types.h <<'END'
#include <iostream>
#include <stdexcept>
struct Base { virtual ~Base() = default; };
struct Derived : Base {};
#if defined(_WIN32) && defined(BUILD_LIBRARY)
#define API __declspec(dllexport)
#elif defined(_WIN32)
#define API __declspec(dllimport)
#else
#define API
#endif
API Base *object();
API void raise_error();
END
cat > library.cpp <<'END'
#include "types.h"
Base *object() {
    static Derived value;
    std::cout << "library " << std::hex;
    return &value;
}
void raise_error() { throw std::runtime_error("caught"); }
END
cat > main.cpp <<'END'
#include "types.h"
int main() {
    if (!dynamic_cast<Derived *>(object())) return 1;
    try { raise_error(); }
    catch (const std::runtime_error &e) {
        std::cout << 42 << ' ' << e.what() << '\n';
        return 0;
    }
    return 2;
}
END
copy_piece() {
    path=$("$runner" resolve "$tonic" "$target" "$1")
    test -f "$path" || { echo "missing piece $1"; exit 1; }
    again=$("$runner" resolve "$tonic" "$target" "$1")
    test "$again" = "$path"
    cp "$path" .
}
link() {
    "$tonic" c++ -target "$target" -nostdlib++ -unwindlib=none -O2 -fPIC "$@"
}
check() (
    target=$1
    echo "building $target"
    mkdir -p "$target"
    cd "$target"
    case $target in
    *linux*)
        copy_piece libc++_shared.so
        readelf -d libc++_shared.so
        rpath='-Wl,-rpath,$ORIGIN'
        link -shared -DBUILD_LIBRARY ../library.cpp ./libc++_shared.so "$rpath" -Wl,-soname,libboundary.so -o libboundary.so
        link -dynamic ../main.cpp ./libboundary.so ./libc++_shared.so "$rpath" -o program
        readelf -d program
        case $target in
        x86_64-*)
            result=$(./program)
            echo "$target $result"
            test "$result" = 'library 2a caught'
            ;;
        esac
        ;;
    *macos)
        copy_piece libc++_shared.dylib
        llvm-nm -gU libc++_shared.dylib > exports
        llvm-objdump --macho --dylibs-used libc++_shared.dylib
        link -shared -DBUILD_LIBRARY ../library.cpp ./libc++_shared.dylib -Wl,-install_name,@rpath/libboundary.dylib -o libboundary.dylib
        link ../main.cpp ./libboundary.dylib ./libc++_shared.dylib -Wl,-rpath,@executable_path -o program
        ;;
    *windows*)
        for file in libc++.dll libunwind.dll libc++.dll.a libunwind.dll.a; do copy_piece "$file"; done
        llvm-readobj --coff-exports libc++.dll libunwind.dll > exports
        link -shared -DBUILD_LIBRARY ../library.cpp ./libc++.dll.a ./libunwind.dll.a -Wl,--out-implib,libboundary.dll.a -o boundary.dll
        link ../main.cpp ./libboundary.dll.a ./libc++.dll.a ./libunwind.dll.a -o program.exe
        ;;
    esac
    if test -f exports; then
        grep __cxa_throw exports
        grep __dynamic_cast exports
        grep '4coutE' exports
    fi
    echo "linked $target"
)
failed=0
shift 3
for target in "$@"; do
    status=0
    (set -e; check "$target") > "$target.log" 2>&1 &
    pid=$!
    wait "$pid" || status=$?
    cat "$target.log"
    if test "$status" != 0; then failed=1; fi
done
exit "$failed"
