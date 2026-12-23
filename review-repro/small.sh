#!/bin/bash
# small.sh <tonic>: the small findings, each with what it prints. macOS on arm64 for the sanitizer row; about a minute.
T=$(cd "$(dirname "$1")" && pwd)/tonic; w=$(mktemp -d); w=$(cd "$w" && pwd -P); cd "$w" || exit 1; export TONIC_GLOBAL_CACHE_DIR=$w/cache
say() { printf '\n== %s\n' "$*"; }
echo 'int main(void){return 0;}' > m.c; echo 'int f(void){return 0;}' > f.c
say "rc: unsupported code pages (expected: exit 1 and shift_jis, ibm037)"
for n in 932 1250 37; do printf '#pragma code_page(%s)\n1 RCDATA { 1 }\n' $n > a.rc; "$T" rc /fo a.res a.rc > log 2>&1; echo "code_page($n) exit $?: $(head -1 log | cut -c1-110)"; done
say "debug info of a file in a sibling folder, and from / (expected: the real path)"
mkdir -p p/build p/build_tools; cp f.c p/build_tools/x.c
(cd p/build && "$T" cc -target x86_64-linux-musl -g -S -emit-llvm "$w/p/build_tools/x.c" -o - | grep -o 'DIFile(filename: "[^"]*"' | head -1)
(cd / && "$T" cc -target x86_64-linux-musl -g -S -emit-llvm "$w/p/build_tools/x.c" -o - | grep -o 'DIFile(filename: "[^"]*"' | head -1)
say "pragma comment(lib) on ELF (expected: links)"
printf '#pragma comment(lib, "m")\nint main(void){return 0;}\n' > pr.c
for t in x86_64-linux-musl x86_64-linux-gnu; do "$T" cc -target $t pr.c -o pr > log 2>&1; echo "$t exit $?: $(grep -m1 error log)"; done
say "no temporary folder, linking an object (expected: all alike)"
for t in x86_64-linux-musl aarch64-macos x86_64-linux-gnu x86_64-windows-gnu; do "$T" cc -target $t -c m.c -o m.o; "$T" cc -target $t m.o -o warm 2> /dev/null; TMPDIR=/nonexistent "$T" cc -target $t m.o -o m > log 2>&1; echo "$t exit $?: $(head -1 log)"; done
say "empty TONIC_GLOBAL_CACHE_DIR (expected: the default cache or an error)"
mkdir here; (cd here && TONIC_GLOBAL_CACHE_DIR= "$T" cc -target x86_64-linux-musl ../m.c -o ../m; echo "exit $?, the working directory now holds: $(ls | tr '\n' ' ')")
say "assembler: -mincremental-linker-compatible (clang writes a time stamp, not 0)"
echo 'nop' > a.s; "$T" cc -target x86_64-windows-gnu -mincremental-linker-compatible -c a.s -o a.o; "$T" cc -target x86_64-windows-gnu -mincremental-linker-compatible -c m.c -o c.o; echo "from .s: $(xxd -s 4 -l 4 -p a.o)  from .c: $(xxd -s 4 -l 4 -p c.o)"
say "versions in targets (expected: honoured or refused)"
for t in x86_64-windows.win7-gnu x86_64-windows.bogus-gnu; do echo "$t exit $("$T" cc -target $t -E -dM -include windows.h -x c /dev/null 2> log | grep -w '_WIN32_WINNT' ; echo "${PIPESTATUS[0]}")"; done
for t in x86_64-linux-gnu.4294967298.31 x86_64-macos.4294967307.0; do "$T" cc -target $t -c m.c -o v.o 2> log; echo "$t exit $?"; done
say "a sanitizer program after a month without use (expected: still runs)"
if [ "$(uname -sm)" = "Darwin arm64" ]; then
"$T" cc -target aarch64-macos -fsanitize=address m.c -o asan && ./asan; echo "fresh: exit $?"
python3 -c 'import os,sys,time
t=time.time()-40*86400
for r,d,f in os.walk(sys.argv[1]):
    for x in d+f: os.utime(os.path.join(r,x),(t,t))' "$TONIC_GLOBAL_CACHE_DIR"
"$T" cc -target x86_64-linux-musl m.c -o other; ./asan > log 2>&1; echo "after another link pruned the cache: exit $?: $(head -1 log | cut -c1-90)"; fi
cd /; rm -rf "$w"
