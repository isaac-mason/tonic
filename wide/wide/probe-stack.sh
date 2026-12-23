#!/usr/bin/env bash
# tonic segfaults while it links CPython with ThinLTO: is it the stack of the worker threads? Only the size in PT_GNU_STACK is changed.
set -uo pipefail
. "$(dirname "$0")/common.sh"
. "$wide/tools.sh"
target=$2
out=$W/results/stack
mkdir -p "$out"
readelf -lW "$TONIC" | grep -E 'GNU_STACK|INTERP|interpreter' | tee "$out/header.txt"
file -b "$TONIC" | cut -c1-200 | tee -a "$out/header.txt"
for size in 1048576 2097152 8388608 16777216; do
    "$PY" "$wide/stack.py" "$TONIC" "$TONIC_ROOT/tonic-$size" $size
    chmod +x "$TONIC_ROOT/tonic-$size"
done
sudo apt-get install -y -qq gdb > /dev/null 2>&1
target_env "$target" tonic
export cell=$W/cells/cpython-stack
mkdir -p "$cell/build"; cd "$cell"
unpack cpython src
cd build
../src/configure --with-lto=thin CC="$CC" CXX="$CXX" AR="$tools/llvm-ar" LLVM_AR="$tools/llvm-ar" > "$out/configure.log" 2>&1
make -k -j "$jobs" > "$out/make.log" 2>&1
grep -E 'Error 139|Segmentation' "$out/make.log"
grep -E '^/opt/tonic/tonic cc .*-o (Programs/_freeze_module|Modules/_testlimitedcapi)' "$out/make.log" > "$out/links.txt"
number=0
while read -r link; do
    number=$((number + 1))
    for program in "$TONIC" "$TONIC_ROOT"/tonic-*; do
        bad=0
        for _ in 1 2 3 4 5; do (eval "${link/\/opt\/tonic\/tonic/$program}") > /dev/null 2>&1 || bad=$((bad + 1)); done
        echo "link $number with $(basename "$program"): $bad of 5 fail"
    done
    (eval "gdb -batch -ex 'set follow-fork-mode child' -ex 'set detach-on-fork off' -ex run -ex 'info registers rsp' -ex 'bt 12' -ex 'bt -8' -ex 'info proc mappings' --args $link") > "$out/gdb-$number.txt" 2>&1
    grep -aE 'SIGSEGV|^#' "$out/gdb-$number.txt" | cut -c1-200 | head -24
done < "$out/links.txt" | tee "$out/links-result.txt"
# A small program: one function whose value depends on a long chain, and one with deep nesting.
cd "$W"
"$PY" - <<'X'
for n in (500, 2000, 8000):
    open(f"chain{n}.c", "w").write("int f(int *p, int x) {\n" + "".join(f"    x = (x ^ p[{i}]) * {2 * i + 3} + (x >> {i % 7 + 1});\n" for i in range(n)) + "    return x;\n}\n")
    open(f"calls{n}.c", "w").write("int g(int);\nint f(int x) {\n" + "".join(f"    if (g(x + {i})) return {i};\n" for i in range(n)) + "    return x;\n}\n")
    open(f"ifs{n}.c", "w").write("int g(int);\nint f(int x) {\n" + "".join(f"    if (g({i})) {{ x += g(x);\n" for i in range(min(n, 250))) + "}" * min(n, 250) + "    return x;\n}\n")
X
for shape in chain500 chain2000 chain8000 calls500 calls2000 calls8000 ifs500; do
    for level in -O0 -O2 -O3; do
        "$TONIC" cc -target "$target" $level -g -flto=thin -c $shape.c -o $shape.o || continue
        for program in "$TONIC" "$TONIC_ROOT/tonic-8388608"; do
            "$program" cc -target "$target" $level -g -flto=thin -shared $shape.o -o $shape.so > /dev/null 2>&1
            echo "$shape $level $(basename "$program"): exit $?"
        done
    done
done 2>&1 | tee "$out/small.txt"
