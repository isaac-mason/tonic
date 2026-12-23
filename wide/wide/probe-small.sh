#!/usr/bin/env bash
# Which options make the small ThinLTO program crash, and what clang's own libunwind says to LuaJIT's table.
set -uo pipefail
. "$(dirname "$0")/common.sh"
. "$wide/tools.sh"
out=$W/results/small
mkdir -p "$out" "$W/small"
cd "$W/small"
for depth in 100 250; do
    awk -v n=$depth 'BEGIN { print "int g(int);\nint f(int x) {"; for (i = 0; i < n; i++) printf "if (g(%d)) { x += g(x);\n", i; for (i = 0; i < n; i++) printf "}"; print "\nreturn x; }" }' > nested$depth.c
done
awk 'BEGIN { print "int g(int);\nint f(int x) {"; for (i = 0; i < 2000; i++) printf "    if (g(x + %d)) return %d;\n", i, i; print "    return x;\n}" }' > returns2000.c
"$PY" "$wide/stack.py" "$TONIC" "$TONIC_ROOT/tonic-8m" 8388608
chmod +x "$TONIC_ROOT/tonic-8m"
target_env x86_64-linux-gnu clang
clang=$CC
{
    for source in nested100 nested250 returns2000; do
        for options in "-O0" "-O0 -g" "-O2" "-O2 -g"; do
            for compiler in "$TONIC cc -target x86_64-linux-gnu" "$TONIC_ROOT/tonic-8m cc -target x86_64-linux-gnu" "$clang"; do
                $compiler $options -flto=thin -c $source.c -o one.o
                crashed=0
                for _ in 1 2 3 4 5; do
                    $compiler $options -flto=thin -shared one.o -o one.so > /dev/null 2>&1
                    [ $? -eq 0 ] || crashed=$((crashed + 1))
                done
                echo "$source $options: ${compiler%% *}: $crashed of 5 fail"
            done
        done
    done
    $clang --rtlib=compiler-rt --unwindlib=libunwind "$wide/register-frame.c" -o register && { LD_LIBRARY_PATH=$RUN_LIBRARIES ./register; echo "clang with its libunwind: exit $?"; }
} 2>&1 | grep -v 'Segmentation fault' | tee "$out/result.txt"
WIDE_CLANG_FLAGS="--rtlib=compiler-rt --unwindlib=libunwind" bash "$wide/run.sh" luajit x86_64-linux-gnu clang
