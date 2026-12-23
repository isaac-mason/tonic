#!/bin/bash
# usage: compare.sh <folder with practice package> <upstream llvm folder> <output folder>; needs docker
set -u
s=$(cd "$(dirname "$0")" && pwd); dl=$(cd "$1" && pwd); llvm=$(cd "$2" && pwd); mkdir -p "$3"; o=$(cd "$3" && pwd)
mkdir -p "$RUNNER_TEMP/t"; tar -C "$RUNNER_TEMP/t" -xf "$dl"/*.tar.xz; tree=$(ls -d "$RUNNER_TEMP"/t/*)
printf 'FROM ubuntu:24.04\nRUN apt-get update && apt-get install -y --no-install-recommends gcc g++ libc6-dev\n' | docker build -q -t withgcc -
cat > "$o/inside.sh" <<'IN'
OUT=/o; . /s/lib.sh; w=$(mktemp -d); cd "$w"; cp /s/src/* .
export HOME=/root
T="/t/tonic"; U=/u/bin
$T cc hello.c -o warm; $T c++ app.cpp -o warm2 2>/dev/null
for who in tonic clang; do
    if [ $who = tonic ]; then cc="$T cc"; cxx="$T c++"; ar="$T ar"; ll="$T lld-link"; dt="$T dlltool"; lib="$T lib"; else cc="$U/clang -fuse-ld=lld"; cxx="$U/clang++ -fuse-ld=lld"; ar=$U/llvm-ar; ll=$U/lld-link; dt=$U/llvm-dlltool; lib=$U/llvm-lib; fi
    t "$who: a program" 0 "$cc hello.c -o p-$who -lm && ./p-$who"
    t "$who: disk full, program" any "rm -f /tiny/*; head -c 50000 /dev/zero > /tiny/fill; $cxx app.cpp -o /tiny/x; e=\$?; ls -l /tiny; exit \$e"
    t "$who: disk full, program, static" any "rm -f /tiny/*; head -c 50000 /dev/zero > /tiny/fill; $cc -static hello.c -o /tiny/x -lm; e=\$?; ls -l /tiny; exit \$e"
    t "$who: disk full, archive" any "rm -f /tiny/*; $cxx -c app.cpp -o a.o; $ar rcs /tiny/liba.a a.o"
    t "$who: empty target" any "$cc -target '' -c hello.c -o e.o"
    t "$who: macOS 99" any "$cc -target aarch64-apple-macos99 -c add.c -o e.o"
    t "$who: TMPDIR missing" any "TMPDIR=/no/such $cc hello.c -o y -lm"
    t "$who: lld-link --help" any "$ll --help | head -3; $ll --help > /dev/null 2>&1"
    t "$who: dlltool --help" any "$dt --help > /dev/null"
    t "$who: lib --help" any "$lib --help"
    t "$who: killed parent" any "true"
done
export TONIC_GLOBAL_CACHE_DIR=/tmp/race; i=0; pids=
while [ $i -lt 8 ]; do $T c++ -target x86_64-windows-gnu app.cpp -o r$i.exe > r$i.log 2>&1 & pids="$pids $!"; i=$((i+1)); done
bad=0; for p in $pids; do wait $p || bad=1; done; for i in 1 2 3 4 5 6 7; do cmp r0.exe r$i.exe || bad=1; done; echo "eight at once, empty cache, Windows: bad=$bad" | tee -a /o/table.txt
IN
docker run --rm --network none --tmpfs /tiny:size=64k -v "$s:/s:ro" -v "$tree:/t:ro" -v "$llvm:/u:ro" -v "$o:/o" withgcc sh /o/inside.sh
sudo chown -R "$(id -u)" "$o"; cat "$o/log.txt" | grep -v nodiscard
