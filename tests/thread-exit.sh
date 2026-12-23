#!/bin/sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
mkdir -p "$2"
cd "$2"
target=${3:-$host_arch-linux-gnu}
src=$here/programs
"$tonic" cc -target "$target" -O2 -pthread -c "$src/thread_host.c" -o host.o
"$tonic" c++ -target "$target" -O2 -pthread host.o "$src/thread_exit.cpp" -o cpp
"$tonic" cc -target "$target" -O2 -pthread -fexceptions host.o "$src/thread_exit.c" -o c
"$tonic" c++ -target "$target" -O2 -pthread -shared -fPIC "$src/thread_exit.cpp" -o plugin.so
gcc -DLOAD_PLUGIN "$src/thread_host.c" -pthread -ldl -o plugin
"$here/thread-exit-run.sh"
"$tonic" cc -target "$target" -fsanitize=undefined "$src/ubsan.c" -o sanitized
if nm --defined-only sanitized | grep -q ' _Unwind_Resume$'; then
    echo "thread-exit: sanitizer linked a private unwinder" >&2
    exit 1
fi

"$tonic" cc -target "$target" -O2 -fno-optimize-sibling-calls -fasynchronous-unwind-tables -c "$src/registered_frame.c" -o bridge.o
"$tonic" objcopy --rename-section .eh_frame=registered bridge.o registered.o
"$tonic" c++ -target "$target" -O2 registered.o "$src/registered_frame.cpp" -o registered || { echo "thread-exit: a registered frame does not link" >&2; exit 1; }
./registered || { echo "thread-exit: no throw through a registered frame ($?)" >&2; exit 1; }

exports() { readelf -W --dyn-syms "$1" | awk '$4 == "FUNC" && $7 != "UND" { print $8 }' | LC_ALL=C sort -u; }
exports "$("$tonic" cc -target "$target" -print-file-name=libgcc_s.so)" > stub
exports "$(gcc -print-file-name=libgcc_s.so.1)" > real
if [ "$(wc -l < stub)" -lt 28 ] || LC_ALL=C comm -23 stub real | grep .; then
    echo "thread-exit: the libgcc_s stub does not match the system's" >&2
    exit 1
fi
