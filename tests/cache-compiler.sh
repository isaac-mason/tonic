#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

configured=$(cd "$(dirname "$tonic_source")/../tonic-build" && pwd)
source=$scratch/source
build=$scratch/build
mkdir "$source" "$source/lib"
for input in CMakeLists.txt bootstrap cross pins cmake src tools tests; do
    cp -R "$repo/$input" "$source/$input"
done
cp -R "$repo/lib/libc" "$source/lib/libc"
ln -s "$(cd "$llvm_source" && pwd)" "$source/llvm-project"

option() {
    sed -n "s/^$1:[^=]*=//p" "$configured/CMakeCache.txt"
}

set --
for name in CMAKE_PREFIX_PATH ZLIB_INCLUDE_DIR ZLIB_LIBRARY zstd_INCLUDE_DIR zstd_LIBRARY zstd_STATIC_LIBRARY; do
    set -- "$@" "-D$name=$(option "$name")"
done
cmake -S "$source" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "$@" > "$scratch/configure.log" 2>&1 || {
    cat "$scratch/configure.log" >&2
    exit 1
}

export TONIC_GLOBAL_CACHE_DIR=$scratch/cache
export TONIC_CACHE_TRACE=1

link_all() {
    trace=$scratch/$1.trace
    : > "$trace"
    while read -r label language target program flags; do
        # shellcheck disable=SC2086
        "$tonic" "$language" -target "$target" "$programs/$program" $flags -o "$out/$1-$label" 2>> "$trace" || {
            echo "cache-compiler: $1: $label did not link" >&2
            cat "$trace" >&2
            exit 1
        }
    done <<'LINKS'
musl c++ x86_64-linux-musl cxx.cpp -dynamic
glibc cc aarch64-linux-gnu.2.28 hello.c
mingw cc x86_64-windows-gnu hello.c
macos cc aarch64-macos hello.c
ubsan c++ x86_64-linux-musl ubsan.cpp -fsanitize=undefined,vptr -dynamic
asan c++ x86_64-linux-musl asan.cpp -fsanitize=address
asan-dylib cc aarch64-macos asan.c -fsanitize=address
asan-dll cc x86_64-windows-gnu asan.c -fsanitize=address
tsan c++ x86_64-linux-musl tsan.cpp -fsanitize=thread
tsan-dylib cc aarch64-macos tsan.c -fsanitize=thread
LINKS
}

use_rebuilt() {
    cmake --build "$build" --target tonic -j "${TONIC_JOBS:-4}" > "$scratch/build.log" 2>&1 || {
        cat "$scratch/build.log" >&2
        exit 1
    }
    rm -f "$tonic"
    cp "$build/tonic" "$tonic"
}

digests() {
    awk '$2 == "hit" || $2 == "build" { print $1 }' "$scratch/$1.trace" | LC_ALL=C sort -u > "$scratch/$1.digests"
}

use_rebuilt
link_all cold
[ "$(count_builds "$scratch/cold.trace")" -gt 0 ]
link_all warm
expect_count "unchanged compiler builds" "$(count_builds "$scratch/warm.trace")" 0 build "$scratch/warm.trace"
echo "case 1: an unchanged compiler reuses every piece"

echo '// A comment is enough to make another compiler.' >> "$source/src/driver.cpp"
use_rebuilt
link_all changed
digests cold
digests changed
LC_ALL=C comm -12 "$scratch/cold.digests" "$scratch/changed.digests" > "$scratch/reused"
if [ -s "$scratch/reused" ]; then
    echo "cache-compiler: a changed compiler reused these pieces:" >&2
    grep -F -f "$scratch/reused" "$scratch/changed.trace" >&2
    exit 1
fi
if [ "$(wc -l < "$scratch/cold.digests")" -ne "$(wc -l < "$scratch/changed.digests")" ]; then
    echo "cache-compiler: a changed compiler used a different number of pieces" >&2
    exit 1
fi
echo "case 2: a changed compiler rebuilds every piece"

cp "$repo/src/driver.cpp" "$source/src/driver.cpp"
use_rebuilt
link_all restored
expect_count "restored compiler builds" "$(count_builds "$scratch/restored.trace")" 0 build "$scratch/restored.trace"
echo "case 3: the first compiler still finds its own pieces"
echo "cache-compiler: PASS"
