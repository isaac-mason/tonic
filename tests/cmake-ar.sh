#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cat > "$work/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(archive C ASM)
add_library(member OBJECT member.c)
set(members)
foreach(index RANGE 1 600)
    list(APPEND members "a member with a long name.txt")
endforeach()
file(WRITE "${CMAKE_BINARY_DIR}/a member with a long name.txt" member)
foreach(sign % & ^)
    execute_process(COMMAND "${CMAKE_AR}" qc "long ${sign}PATH${sign}.a" ${members} WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
add_executable(embedded embedded.c embed.S)
set_source_files_properties(embed.S PROPERTIES COMPILE_DEFINITIONS "EMBEDDED=\"${CMAKE_CURRENT_SOURCE_DIR}/member.c\"" OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/member.c")
add_library(regular STATIC $<TARGET_OBJECTS:member>)
add_custom_target(custom ALL
    COMMAND "${CMAKE_AR}" qcs "custom library.a" $<TARGET_OBJECTS:member>
    COMMAND "${CMAKE_RANLIB}" "custom library.a"
    DEPENDS member VERBATIM)
EOF
echo 'int answer(void) { return 42; }' > "$work/member.c"
echo 'extern const char embedded_start[], embedded_end[]; int main(void) { return embedded_end == embedded_start; }' > "$work/embedded.c"
cp "$root/tests/programs/system/embed.S" "$work"
cmake -G Ninja -S "$work" -B "$work/build directory" \
    -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" \
    -DTONIC_TARGET=x86_64-linux-musl
cmake --build "$work/build directory"
for library in "custom library.a" libregular.a; do
    "$tonic" ar t "$work/build directory/$library" | grep -Fq 'member.c.o'
done
grep -aq 'int answer(void) { return 42; }' "$work/build directory/embedded"
for sign in % '&' '^'; do
    count=$("$tonic" ar t "$work/build directory/long ${sign}PATH$sign.a" | grep -c 'a member with a long name.txt')
    [ "$count" = 600 ] || { echo "cmake-ar: long ${sign}PATH$sign.a holds $count members" >&2; exit 1; }
done
