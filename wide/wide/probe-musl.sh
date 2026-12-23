#!/usr/bin/env bash
# LuaJIT and OpenSSL on musl again with a dynamic link; LuaJIT with clang and LLVM's libunwind; __register_frame alone.
set -uo pipefail
. "$(dirname "$0")/common.sh"
. "$wide/tools.sh"
out=$W/results/register-frame
mkdir -p "$out"
for compiler in tonic clang; do
    target_env x86_64-linux-gnu "$compiler"
    $CC "$wide/register-frame.c" -o "$W/register" && { "$W/register" 2>&1; echo "$compiler: exit $?"; }
    if [ "$compiler" = clang ]; then
        $CC --unwindlib=libunwind "$wide/register-frame.c" -o "$W/register" && { LD_LIBRARY_PATH=$RUN_LIBRARIES "$W/register" 2>&1; echo "clang with libunwind: exit $?"; }
    fi
done 2>&1 | tee "$out/result.txt"
sh "$wide/thinlto-stack.sh" "$TONIC" x86_64-linux-gnu 2>&1 | tail -2 | tee -a "$out/result.txt"
WIDE_TONIC_FLAGS=-dynamic bash "$wide/run.sh" "luajit openssl" x86_64-linux-musl tonic
mv "$W/results/cells.txt" "$W/results/cells-dynamic.txt"
mv "$W/results/luajit" "$W/results/luajit-dynamic"
WIDE_CLANG_FLAGS="--unwindlib=libunwind" bash "$wide/run.sh" luajit x86_64-linux-gnu clang
