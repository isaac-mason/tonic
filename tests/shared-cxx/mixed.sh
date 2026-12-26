#!/bin/sh
set -eu
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
dir=$(cd "$(dirname "$0")" && pwd)
target=$(uname -m)-linux-gnu
mkdir -p "$2"
cd "$2"
option=$(cat "$dir/option.txt")
cp "$("$tonic" c++ -target "$target" -print-file-name=libc++_shared.so)" .
gcc "$dir/host.c" -ldl -pthread -o host
g++ -fPIC -shared "$dir/plugin.cpp" -o system.so -pthread
"$tonic" c++ -target "$target" "$option" -fPIC -shared "$dir/plugin.cpp" -o tonic.so
failed=0
for mode in global local; do
    for first in './tonic.so ./system.so' './system.so ./tonic.so' 'libgcc_s.so.1 ./tonic.so' './tonic.so libgcc_s.so.1'; do
        for plugin in ./tonic.so ./system.so; do
            for action in raising leaving waiting; do
                status=0
                timeout 10 env LD_DEBUG=bindings ./host "$mode" $first "$plugin" "$action" 2> trace || status=$?
                echo "mix $mode $first $plugin $action status=$status"
                if test "$status" != 0 || grep -E 'binding file .* to .*libc\+\+_shared.so .*_Unwind_' trace; then
                    echo "mixed unwinding failed"
                    failed=1
                fi
            done
        done
    done
done
exit "$failed"
