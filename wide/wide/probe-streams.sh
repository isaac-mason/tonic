#!/usr/bin/env bash
# What breaks when a C++ stream, a terminate handler or an exception crosses a shared library that has its own libc++.
set -uo pipefail
. "$(dirname "$0")/common.sh"
. "$wide/tools.sh"
target=$2
out=$W/results/streams
mkdir -p "$out" "$W/streams"
cd "$W/streams"
cat > put.cpp <<'X'
#include HEADER
#ifdef _WIN32
__declspec(dllexport)
#endif
void put(std::ostream &stream) { stream << 42 << ' ' << 1.5; }
X
cat > use.cpp <<'X'
#include <cstdio>
#include <sstream>
void put(std::ostream &stream);
int main() { std::ostringstream stream; put(stream); std::printf("[%s]\n", stream.str().c_str()); return stream.str() == "42 1.5" ? 0 : 1; }
X
cat > end.cpp <<'X'
#include <stdexcept>
void end() noexcept { throw std::runtime_error("end"); }
X
cat > ends.cpp <<'X'
#include <cstdio>
#include <cstdlib>
#include <exception>
void end() noexcept;
int main() { std::set_terminate([] { std::puts("handler ran"); std::fflush(stdout); std::_Exit(0); }); end(); }
X
"$PY" -m venv "$W/zig" > /dev/null && "$W/zig/bin/pip" -q install ziglang==0.14.1 2>&1 | tail -1
attempt() {
    local name=$1 cxx=$2 library
    mkdir -p "$name"
    for header in ostream iostream; do
        $cxx -O1 -shared -fPIC "-DHEADER=<$header>" put.cpp -o "$name/libput-$header.so" && $cxx -O1 use.cpp "$name/libput-$header.so" -o "$name/use-$header" || { echo "$name $header: does not build"; continue; }
        LD_LIBRARY_PATH=$RUN_LIBRARIES "$name/use-$header" > "$name/$header.txt" 2>&1
        echo "$name, library includes <$header>: exit $? $(tail -1 "$name/$header.txt")"
    done
    $cxx -O1 -shared -fPIC end.cpp -o "$name/libend.so" && $cxx -O1 ends.cpp "$name/libend.so" -o "$name/ends" || return
    LD_LIBRARY_PATH=$RUN_LIBRARIES "$name/ends" > "$name/ends.txt" 2>&1
    echo "$name, terminate handler: exit $? $(tail -1 "$name/ends.txt")"
}
{
    for compiler in tonic clang clang-private; do target_env "$target" "$compiler"; attempt "$compiler" "$CXX"; done
    RUN_LIBRARIES=
    attempt gcc g++
    attempt gcc-private "g++ -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL"
    attempt zig "$W/zig/bin/python -m ziglang c++ -target $target"
} 2>&1 | tee "$out/streams.txt"
target_env "$target" tonic
for compiler in tonic clang; do
    target_env "$target" "$compiler"
    export cell=$W/cells/hash-$compiler
    mkdir -p "$cell"; cd "$cell"
    unpack abseil src; unpack googletest googletest
    cmake -S src -B build -G Ninja $TOOLCHAIN -DCMAKE_BUILD_TYPE=Release -DABSL_BUILD_TESTING=ON -DBUILD_TESTING=ON \
        -DABSL_LOCAL_GOOGLETEST_DIR="$cell/googletest" -DCMAKE_CXX_STANDARD=17 > "$out/hash-$compiler.log" 2>&1
    cmake --build build -j "$jobs" --target absl_hash_test >> "$out/hash-$compiler.log" 2>&1 || { echo "hash $compiler: build failed"; continue; }
    test=$(find build -name absl_hash_test -type f | head -1)
    bad=0
    for _ in $(seq 200); do
        LD_LIBRARY_PATH=$RUN_LIBRARIES "$test" --gtest_filter='SwisstableCollisions.LowEntropyStrings' > one.log 2>&1 || { bad=$((bad + 1)); grep -h actual one.log >> "$out/hash-$compiler-bad.txt"; }
    done
    echo "hash $compiler: $bad of 200 runs fail" | tee -a "$out/streams.txt"
done
