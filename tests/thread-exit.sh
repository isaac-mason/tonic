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
