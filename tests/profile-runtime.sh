#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
llvm_source=$(cd "$2" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM

ln -s "$llvm_source" "$work/llvm-project"
echo 'int main(void) { return 0; }' > "$work/main.c"
cat > "$work/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.20)
project(profile_runtime C CXX)
include_directories("$root/src")
add_executable(tonic main.c)
include("$root/cmake/ProfileRuntime.cmake")
EOF

for target in x86_64-linux-musl aarch64-linux-musl x86_64-windows-gnu aarch64-windows-gnu x86_64-macos aarch64-macos; do
    if ! cmake -G Ninja -S "$work" -B "$work/$target" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" \
        -DTONIC_TARGET="$target" -DCMAKE_BUILD_TYPE=Release > "$work/log" 2>&1 ||
        ! cmake --build "$work/$target" --target tonic_profile > "$work/log" 2>&1; then
        grep -E "error|Error" "$work/log" >&2 || tail -n 20 "$work/log" >&2
        echo "profile-runtime: $target failed" >&2
        exit 1
    fi
    echo "profile-runtime: $target passed"
done
