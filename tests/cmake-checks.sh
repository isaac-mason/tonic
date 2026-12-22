#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
. "$root/tests/host.sh"
targets=${TONIC_CMAKE_TARGETS:-"x86_64-linux-musl x86_64-linux-gnu x86_64-windows-gnu x86_64-linux-none wasm32-freestanding"}
if [ -z "${TONIC_CMAKE_TARGETS:-}" ]; then
    case $host_os in
    macos) native=$host_arch-macos ;;
    linux) native=$host_arch-linux-musl ;;
    windows) native=$host_arch-windows-gnu ;;
    esac
    case " $targets " in
    *" $native "*) ;;
    *) targets="$targets $native" ;;
    esac
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [ "$host_os" = windows ]; then
    root=$(cygpath -am "$root")
    tonic=$(cygpath -am "$tonic")
    work=$(cygpath -am "$work")
fi

cat > "$work/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(checks C)
include(CheckCSourceCompiles)
include(CheckFunctionExists)
include(CheckIncludeFile)
include(CheckLibraryExists)

function(expect name expected)
    if((expected AND NOT ${name}) OR (NOT expected AND ${name}))
        message(SEND_ERROR "${TONIC_TARGET}: ${name} is '${${name}}', expected ${expected}")
    endif()
endfunction()

add_library(answer STATIC answer.c)
check_include_file(tonic_missing.h HAVE_MISSING_H)
expect(HAVE_MISSING_H FALSE)
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    return()
endif()

set(hosted TRUE)
if(TONIC_TARGET MATCHES "-linux-none")
    set(hosted FALSE)
endif()
set(linux FALSE)
set(macos FALSE)
set(windows FALSE)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(linux ${hosted})
elseif(APPLE)
    set(macos TRUE)
elseif(WIN32)
    set(windows TRUE)
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|ARM64)$")
        message(SEND_ERROR "${TONIC_TARGET}: CMAKE_SYSTEM_PROCESSOR is ${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    if(CMAKE_HOST_WIN32 AND CMAKE_SYSTEM_PROCESSOR STREQUAL CMAKE_HOST_SYSTEM_PROCESSOR)
        expect(CMAKE_CROSSCOMPILING FALSE)
    endif()
endif()

check_function_exists(puts HAVE_PUTS)
check_function_exists(tonic_missing_function HAVE_MISSING_FUNCTION)
check_function_exists(memfd_create HAVE_MEMFD_CREATE)
check_function_exists(kqueue HAVE_KQUEUE)
check_function_exists(_beginthreadex HAVE_BEGINTHREADEX)
check_library_exists(m cos "" HAVE_LIBM)
check_library_exists(tonic_missing_library puts "" HAVE_MISSING_LIBRARY)
check_library_exists(m tonic_missing_function "" HAVE_MISSING_IN_LIBM)
check_include_file(stdio.h HAVE_STDIO_H)
check_c_source_compiles("int main(void) { return 0; }" LINKS_MAIN)
check_c_source_compiles("int tonic_missing_function(void); int main(void) { return tonic_missing_function(); }" LINKS_UNDEFINED)
expect(HAVE_PUTS ${hosted})
expect(HAVE_MISSING_FUNCTION FALSE)
expect(HAVE_MEMFD_CREATE ${linux})
expect(HAVE_KQUEUE ${macos})
expect(HAVE_BEGINTHREADEX ${windows})
expect(HAVE_LIBM ${hosted})
expect(HAVE_MISSING_LIBRARY FALSE)
expect(HAVE_MISSING_IN_LIBM FALSE)
expect(HAVE_STDIO_H ${hosted})
expect(LINKS_MAIN TRUE)
expect(LINKS_UNDEFINED FALSE)
EOF
echo 'int answer(void) { return 42; }' > "$work/answer.c"

failed=0
for target in $targets; do
    if cmake -G Ninja -S "$work" -B "$work/$target" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
        -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" > "$work/log" 2>&1 &&
        cmake --build "$work/$target" >> "$work/log" 2>&1; then
        echo "$target cmake checks passed"
    else
        failed=1
        cat "$work/log" >&2
        echo "$target cmake checks failed"
    fi
done
exit $failed
