#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cat > "$work/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(archive C)
add_library(member OBJECT member.c)
add_library(regular STATIC $<TARGET_OBJECTS:member>)
add_custom_target(custom ALL
    COMMAND "${CMAKE_AR}" qcs "custom library.a" $<TARGET_OBJECTS:member>
    COMMAND "${CMAKE_RANLIB}" "custom library.a"
    DEPENDS member VERBATIM)
EOF
echo 'int answer(void) { return 42; }' > "$work/member.c"
cmake -G Ninja -S "$work" -B "$work/build directory" \
    -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" \
    -DTONIC_TARGET=x86_64-linux-musl
cmake --build "$work/build directory"
for library in "custom library.a" libregular.a; do
    "$tonic" ar t "$work/build directory/$library" | grep -Fq 'member.c.o'
done
