#!/bin/sh
set -eu

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "usage: tests/run-programs.sh <directory written by tests/programs.sh> [target list]" >&2
    exit 2
fi
output=$(cd "$1" && pwd)
list=${2:-}
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
status=0
seen=

row() {
    echo "$1 $2 $3"
    case $3 in
    missing | failed) status=1 ;;
    esac
    if [ "$3" = passed ]; then
        seen="$seen $1/$2"
    fi
}

run_program() {
    target=$1
    program=$2
    path=$3
    case $program in
    hello | hello-debug | pie) expected=hello ;;
    threads) expected="threads total=10000 sum=20 len=7" ;;
    cxx) expected="cxx shapes=7 a=3 caught=3 sum=1998" ;;
    cxx-shared) expected="library 2a ok" ;;
    use-library) expected="in lib
42" ;;
    *)
        echo "run-programs: $path has no expected output" >&2
        row "$target" "$program" failed
        return
        ;;
    esac
    if [ ! -f "$output/$path" ]; then
        row "$target" "$program" missing
        return
    fi
    result=0
    if [ "$target" = wasm32-wasi-musl ]; then
        actual=$(node "$here/bar/wasi.js" "$output/$path") || result=$?
    elif [ "$program" = cxx-shared ]; then
        actual=$(run_target "$target" "$output" env LD_LIBRARY_PATH="./library-$target" "./$path" < /dev/null) || result=$?
    elif [ "$program" = use-library ]; then
        actual=$(run_target "$target" "$output" env LD_LIBRARY_PATH=. "./$path" < /dev/null) || result=$?
    else
        actual=$(run_target "$target" "$output" "./$path" < /dev/null) || result=$?
    fi
    if [ "$result" = 77 ]; then
        row "$target" "$program" built
    elif [ "$result" = 0 ] && [ "$(printf '%s' "$actual" | tr -d '\r')" = "$expected" ]; then
        row "$target" "$program" passed
    else
        row "$target" "$program" failed
        echo "$path returned $result, output $actual" >&2
    fi
}

run_wasm() {
    if node "$here/bar/wasm.js" "$output" "$1"; then
        row "$1" hello passed
        row "$1" threads passed
    else
        row "$1" hello failed
        row "$1" threads failed
    fi
}

if [ -n "$list" ]; then
    while read -r target minimum; do
        case $target in *-freestanding) continue ;; esac
        extension=
        case $target in *windows*) extension=.exe ;; esac
        for program in hello hello-debug threads cxx; do
            case $target/$program in wasm32-wasi-musl/threads | wasm32-wasi-musl/cxx) continue ;; esac
            run_program "$target" "$program" "$program-$target$extension"
        done
    done < "$list"
    for target in wasm32-freestanding wasm64-freestanding; do
        run_wasm "$target"
    done
    exit "$status"
fi

for file in "$output"/*; do
    path=${file##*/}
    case $path in
    library-* | *.wasm | *.pdb | *.dSYM) continue ;;
    *-x86_64-*) program=${path%%-x86_64-*} ;;
    *-aarch64-*) program=${path%%-aarch64-*} ;;
    *)
        echo "run-programs: $path is not a program for a known target" >&2
        status=1
        continue
        ;;
    esac
    target=${path#"$program"-}
    run_program "${target%.exe}" "$program" "$path"
done
for target in wasm32-freestanding wasm64-freestanding; do
    run_wasm "$target"
done

case $host_os in
macos) native="$host_arch-macos $host_arch-macos.11.0" ;;
linux) native="$host_arch-linux-musl $host_arch-linux-gnu" ;;
windows) native=$host_arch-windows-gnu ;;
*) native=unknown ;;
esac
for target in $native; do
    programs="hello hello-debug threads cxx"
    case $target in
    *-linux-*) programs="$programs use-library pie" ;;
    *-macos | *-windows-gnu) programs="$programs use-library" ;;
    esac
    for program in $programs; do
        case "$seen " in
        *" $target/$program "*) ;;
        *)
            echo "run-programs: $program for $target did not run on this host" >&2
            status=1
            ;;
        esac
    done
done
exit "$status"
