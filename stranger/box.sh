#!/bin/sh
# usage: box.sh <part>; runs inside a container without a network
. /s/lib.sh
part=$1
arch=$(uname -m)
case $arch in x86_64) other=aarch64 ;; *) other=x86_64 ;; esac
work=$(mktemp -d); cd "$work"; cp /s/src/* .
all="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"
isolated() {
    t "no network: interfaces" 0 "cat /proc/net/dev"
    t "no other compiler on PATH or in /usr/bin" 0 "for n in cc gcc g++ clang clang++ c++ ld ld.lld ld.bfd as ar make ninja cmake python3 perl; do command -v \$n; done; ls /usr/include /usr/lib/gcc 2>&1 | head -5; true"
}
case $part in
first)
    section "first contact in $IMAGE"
    isolated
    t "checksum" 0 "cd /dl && sha256sum -c *.sha256"
    t "unpack with tar xf" 0 "tar xf /dl/*.tar.xz"
    ;;
readme)
    section "README word for word, tonic on PATH"
    isolated
    export HOME=/root PATH=/t:$PATH
    t "tonic alone" fail "tonic"
    t "tonic --version" 0 "tonic --version"
    t "tonic --help" any "tonic --help"
    t "README line 1" 0 "tonic cc -target aarch64-macos hello.c -o hello"
    t "README line 2" 0 "tonic c++ -target x86_64-windows-gnu app.cpp -o app.exe"
    for c in ld.lld ld64.lld lld-link wasm-ld ar ranlib dlltool lib objcopy rc clang-scan-deps; do
        t "tonic $c alone" any "tonic $c"
        t "tonic $c --help" 0 "tonic $c --help"
    done
    t "README clang-scan-deps line" 0 "tonic clang-scan-deps -format=p1689 -- tonic c++ -target aarch64-macos -std=c++20 -c app.cpp -o app.o" '"rules"'
    t "without -target: C" 0 "tonic cc hello.c -o native && ./native" "hello from C"
    t "without -target: C++" 0 "tonic c++ app.cpp -o nativexx && ./nativexx" "hello from C++"
    t "which target is the host's" 0 "tonic cc -print-target-triple; tonic cc -dumpmachine"
    t "ar, ranlib, objcopy at work" 0 "tonic cc -c add.c -o add.o && tonic ar rcs libadd.a add.o && tonic ranlib libadd.a && tonic ar t libadd.a && tonic objcopy --strip-all native stripped && ./stripped"
    t "default cache place" 0 "du -sh /root/.cache/tonic; ls /root/.cache/tonic"
    t "chosen cache place" 0 "TONIC_GLOBAL_CACHE_DIR=/tmp/mycache tonic cc hello.c -o h2 && ls /tmp/mycache"
    t "README building from source, in the package" any "cd /t && ls bootstrap cross pins update tools/README.md; ./bootstrap"
    ;;
targets)
    section "every documented target"
    export TONIC_GLOBAL_CACHE_DIR=/tmp/cache PATH=/t:$PATH
    for target in $all; do
        case $target in *windows*) x=.exe ;; *) x= ;; esac
        d=/o/out/$target; mkdir -p "$d"
        t "$target C" 0 "tonic cc -target $target hello.c -o $d/hello$x"
        t "$target C++ (first use)" 0 "tonic c++ -target $target app.cpp -o $d/app$x"
        t "$target C++ (again)" 0 "tonic c++ -O2 -target $target app.cpp -o $d/app-O2$x"
    done
    for arch_ in x86_64 aarch64; do
        d=/o/out/$arch_-linux-gnu.2.17; mkdir -p "$d"
        t "$arch_ glibc 2.17 C++" 0 "tonic c++ -target $arch_-linux-gnu.2.17 app.cpp -o $d/app"
    done
    for bits in 32 64; do
        d=/o/out/wasm$bits-freestanding; mkdir -p "$d"
        t "wasm$bits hello.c as for the others" any "tonic cc -target wasm$bits-freestanding hello.c -o hello.wasm"
        t "wasm$bits a function, as for the others" any "tonic cc -target wasm$bits-freestanding add.c -o add.wasm"
        t "wasm$bits a function, linked by hand" 0 "tonic cc -target wasm$bits-freestanding -nostdlib -Wl,--no-entry -Wl,--export=add add.c -o $d/add.wasm"
        t "wasm$bits C++ object" 0 "printf 'template<class T> T twice(T v) { return v + v; } extern \"C\" int two(int v) { return twice(v); }' > w.cpp && tonic c++ -target wasm$bits-freestanding -c w.cpp -o w.o"
        t "wasm$bits C++ library header" any "printf '#include <vector>\nint n(std::vector<int>&v){return (int)v.size();}' > v.cpp && tonic c++ -target wasm$bits-freestanding -c v.cpp -o v.o"
    done
    t "-target x86_64-linux" any "tonic cc -target $arch-linux hello.c -o plain && ./plain"
    (cd /o/out && sha256sum */* > /o/digests.txt)
    ;;
place)
    section "place: $PLACE as uid $(id -u), HOME=$HOME"
    p=$PLACE
    t "the folder is read-only" fail "touch '$p/probe'"
    t "C and C++ from there" 0 "TONIC_GLOBAL_CACHE_DIR=$work/c '$p/tonic' cc hello.c -o h && ./h && TONIC_GLOBAL_CACHE_DIR=$work/c '$p/tonic' c++ app.cpp -o a && ./a" "hello from C++"
    mkdir links
    ln -s "$p/tonic" links/tonic; ln -s "$p" links/folder
    t "through a link to the program" 0 "TONIC_GLOBAL_CACHE_DIR=$work/c links/tonic c++ app.cpp -o a2 && ./a2 && cmp a a2" "hello from C++"
    t "through a link to the folder" 0 "TONIC_GLOBAL_CACHE_DIR=$work/c links/folder/tonic c++ app.cpp -o a3 && ./a3 && cmp a a3" "hello from C++"
    t "through a link on PATH" 0 "PATH=$work/links:\$PATH TONIC_GLOBAL_CACHE_DIR=$work/c tonic c++ app.cpp -o a4 && ./a4" "hello from C++"
    mkdir -p "dir é 空 x"; cp hello.c "dir é 空 x/héllo wörld.c"
    t "source and output with spaces and letters" 0 "TONIC_GLOBAL_CACHE_DIR='$work/dir é 空 x/cache' '$p/tonic' cc 'dir é 空 x/héllo wörld.c' -o 'dir é 空 x/prög ram' && 'dir é 空 x/prög ram'" "hello from C"
    t "default cache for this user" any "'$p/tonic' cc hello.c -o h5 && ./h5"
    t "without HOME" any "unset HOME XDG_CACHE_HOME; '$p/tonic' cc hello.c -o h6 && ./h6"
    t "without HOME, compile only" 0 "unset HOME XDG_CACHE_HOME; '$p/tonic' cc -c hello.c -o h7.o"
    ;;
race)
    section "processes that start with an empty cache together"
    export PATH=/t:$PATH
    cat > race.sh <<'R'
cache=$1; n=$2; target=$3; shift 3
export TONIC_GLOBAL_CACHE_DIR=$cache
i=0; pids=
while [ $i -lt $n ]; do tonic c++ -target $target app.cpp -o r$i > r$i.log 2>&1 & pids="$pids $!"; i=$((i+1)); done
bad=0; for p in $pids; do wait $p || { bad=1; echo "process $p exit $?"; }; done
i=0; while [ $i -lt $n ]; do cat r$i.log; cmp r0 r$i || bad=1; i=$((i+1)); done
ls $cache/tmp 2>/dev/null
exit $bad
R
    t "two, C++, host" 0 "sh race.sh /tmp/r1 2 $arch-linux-musl && ./r0" "hello from C++"
    t "two again, another cache" 0 "sh race.sh /tmp/r2 2 $arch-linux-musl"
    t "eight, C++, Windows" 0 "sh race.sh /tmp/r3 8 x86_64-windows-gnu"
    t "four targets at once" 0 "export TONIC_GLOBAL_CACHE_DIR=/tmp/r4; p=; for x in x86_64-linux-gnu aarch64-macos aarch64-windows-gnu x86_64-linux-musl; do tonic c++ -target \$x app.cpp -o m-\$x & p=\"\$p \$!\"; done; b=0; for i in \$p; do wait \$i || b=1; done; exit \$b"
    cat > stop.sh <<'R'
export TONIC_GLOBAL_CACHE_DIR=/tmp/stop$1
tonic c++ app.cpp -o s > s.log 2>&1 & p=$!
sleep 4; kill -$1 $p; wait $p; echo "stopped: exit $?"
sleep 1; n=0; for c in /proc/[0-9]*/cmdline; do tr '\0' ' ' < $c 2>/dev/null | grep -q '^[^ ]*tonic ' && n=$((n+1)); done; echo "tonic processes left after 1 s: $n"
cat s.log; ls /tmp/stop$1/tmp
tonic c++ app.cpp -o s && ./s
R
    t "stopped with TERM on first use, then again" 0 "sh stop.sh TERM" "hello from C++"
    t "stopped with KILL on first use, then again" 0 "sh stop.sh KILL" "hello from C++"
    ;;
wrong)
    section "wrong use"
    export PATH=/t:$PATH TONIC_GLOBAL_CACHE_DIR=/tmp/cache HOME=/root
    for bad in sparc-linux riscv64-linux-musl i386-linux-gnu x86_64-windows-msvc x86_64-pc-windows-msvc wasm32-wasi aarch64-linux-android x86_64-freebsd x86_64-linux-gnu.9.99 x86_64-linux-gnu.2.10 aarch64-macos.99 aarch64-macos.x windows linux nonsense x86_64 x86_64-linux-mussl; do
        t "target $bad" fail "tonic cc -target $bad hello.c -o x" "$bad"
    done
    t "empty target" fail "tonic cc -target '' hello.c -o x"
    t "-target last" fail "tonic cc hello.c -o x -target"
    t "--target= spelling" 0 "tonic cc --target=$arch-linux-musl hello.c -o x"
    t "missing file" fail "tonic cc nothere.c -o x" "nothere.c"
    t "missing file, C++" fail "tonic c++ nothere.cpp -o x" "nothere.cpp"
    t "missing object" fail "tonic cc nothere.o -o x" "nothere.o"
    t "no input" fail "tonic cc"
    t "bad flag" fail "tonic cc --no-such-flag hello.c -o x" "--no-such-flag"
    t "bad -f flag" fail "tonic cc -fno-such-flag hello.c -o x" "-fno-such-flag"
    t "bad linker flag" fail "tonic cc -Wl,--no-such-flag hello.c -o x" "--no-such-flag"
    t "unknown command" fail "tonic gcc hello.c"
    t "command forgotten" fail "tonic hello.c -o x"
    t "tonic help" any "tonic help"
    t "tonic -h" any "tonic -h"
    t "tonic cc --help" 0 "tonic cc --help"
    t "compile error" fail "tonic cc broken.c -o x" "undeclared"
    t "link error" fail "tonic cc undefined.c -o x" "nowhere"
    t "missing library" fail "tonic cc hello.c -lnosuch -o x" "nosuch"
    t "C++ file with cc" any "tonic cc app.cpp -o x"
    t "output folder missing" fail "tonic cc hello.c -o no/such/folder/x"
    t "object folder missing" fail "tonic cc -c hello.c -o no/such/folder/x.o"
    mkdir adir
    t "output is a folder" fail "tonic cc hello.c -o adir"
    t "warm the cache" 0 "tonic cc hello.c -o x && tonic c++ app.cpp -o xx"
    t "disk full: cache" fail "TONIC_GLOBAL_CACHE_DIR=/small/c tonic c++ app.cpp -o x; e=\$?; df /small; exit \$e" "/small/c"
    t "disk full: cache, C" any "TONIC_GLOBAL_CACHE_DIR=/tiny/c tonic cc hello.c -o x" "/tiny/c"
    t "disk full: object" fail "head -c 60000 /dev/zero > /tiny/fill; tonic c++ -c app.cpp -o /tiny/x.o" "No space left"
    t "disk full: program" fail "tonic c++ app.cpp -o /tiny/xx"
    t "disk full: left behind" 0 "ls -la /tiny"
    t "disk full: archive" fail "tonic c++ -c app.cpp -o app.o && tonic ar rcs /tiny/libapp.a app.o"
    t "disk full: TMPDIR" any "TMPDIR=/tiny tonic c++ app.cpp -o x9"
    t "object to /dev/full" fail "tonic c++ -c app.cpp -o /dev/full"
    t "preprocess to a full pipe" fail "tonic cc -E hello.c > /dev/full"
    t "TMPDIR missing" 0 "TMPDIR=/no/such tonic cc hello.c -o x"
    t "cache is a file" fail "touch /tmp/afile; TONIC_GLOBAL_CACHE_DIR=/tmp/afile tonic cc hello.c -o x" "/tmp/afile"
    t "cache variable empty" any "cd /tmp && mkdir -p e && cd e && TONIC_GLOBAL_CACHE_DIR= tonic cc $work/hello.c -o x; ls -a"
    t "cache relative" any "TONIC_GLOBAL_CACHE_DIR=rel tonic cc hello.c -o x && ls rel"
    t "cache with noexec" any "TONIC_GLOBAL_CACHE_DIR=/noexec/c tonic cc hello.c -o x && ./x"
    t "tonic copied without lib" any "mkdir alone && cp /t/tonic alone/ && alone/tonic cc hello.c -o x"
    t "tonic copied without lib, --version" any "alone/tonic --version"
    t "chmod-ed source" any "cp hello.c secret.c; chmod 000 secret.c; tonic cc secret.c -o x"
    ;;
user)
    section "unwritable cache as uid $(id -u), HOME=$HOME"
    export PATH=/t:$PATH
    t "cache under / (docker --user)" fail "tonic cc hello.c -o x"
    t "cache folder without permission" fail "TONIC_GLOBAL_CACHE_DIR=/root/c tonic c++ app.cpp -o x" "/root/c"
    t "compile only needs no cache" 0 "tonic cc -c hello.c -o x.o"
    t "output without permission" fail "TONIC_GLOBAL_CACHE_DIR=/tmp/uc tonic cc hello.c -o /usr/x" "/usr/x"
    ;;
cmake)
    section "CMake with $TREE"
    cp -r /s/proj proj; cd proj
    export TONIC_GLOBAL_CACHE_DIR=/tmp/cache
    t "tools here" 0 "cmake --version; ninja --version; command -v cc gcc clang make pkg-config python3; true"
    t "native configure" 0 "cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE='$TREE/cmake/tonic.cmake'"
    t "native build" 0 "cmake --build build"
    t "native test" 0 "ctest --test-dir build --output-on-failure"
    t "native install" 0 "cmake --install build --prefix /tmp/inst --strip && /tmp/inst/bin/demo" "greetings cmake 42"
    t "strip in the cache" 0 "grep -E 'CMAKE_(STRIP|INSTALL_NAME_TOOL|AR|LINKER|NM|OBJDUMP|C_COMPILER|SYSTEM_NAME|MAKE_PROGRAM):' build/CMakeCache.txt; ls -l build/demo /tmp/inst/bin/demo"
    for target in $all; do
        d=/o/out/cmake/$target
        t "cmake $target" 0 "cmake -B b-$target -G Ninja -DCMAKE_TOOLCHAIN_FILE='$TREE/cmake/tonic.cmake' -DTONIC_TARGET=$target && cmake --build b-$target && cmake --install b-$target --prefix $d"
    done
    t "cmake wasm32" any "cmake -B b-w -G Ninja -DCMAKE_TOOLCHAIN_FILE='$TREE/cmake/tonic.cmake' -DTONIC_TARGET=wasm32-freestanding && cmake --build b-w"
    t "relative toolchain path" any "ln -sfn '$TREE' ../tree; cmake -B b-rel -G Ninja -DCMAKE_TOOLCHAIN_FILE=../tree/cmake/tonic.cmake && cmake --build b-rel"
    t "<tonic> read as the program" fail "cmake -B b-prog -G Ninja -DCMAKE_TOOLCHAIN_FILE='$TREE/tonic/cmake/tonic.cmake'"
    t "without -G Ninja" any "cmake -B b-nog -DCMAKE_TOOLCHAIN_FILE='$TREE/cmake/tonic.cmake'"
    t "unknown target" fail "cmake -B b-bad -G Ninja -DCMAKE_TOOLCHAIN_FILE='$TREE/cmake/tonic.cmake' -DTONIC_TARGET=x86_64-windows-msvc"
    t "nonsense target" fail "cmake -B b-bad2 -G Ninja -DCMAKE_TOOLCHAIN_FILE='$TREE/cmake/tonic.cmake' -DTONIC_TARGET=nonsense"
    ;;
old)
    section "tonic itself in $IMAGE"
    t "system" 0 "cat /etc/os-release /etc/redhat-release 2>/dev/null | head -3; uname -r; ls /lib/ld-musl* /lib*/libc.so.6 /lib/*/libc.so.6 2>/dev/null; true"
    export TONIC_GLOBAL_CACHE_DIR=/tmp/cache HOME=/root
    t "unpack here" any "mkdir /tmp/u && cd /tmp/u && tar xf /dl/*.tar.xz"
    t "--version" 0 "/t/tonic --version"
    t "C++ static" 0 "/t/tonic c++ app.cpp -o a && ./a" "hello from C++"
    t "C++ glibc default" any "/t/tonic c++ -target $arch-linux-gnu app.cpp -o g && ./g"
    ;;
esac
