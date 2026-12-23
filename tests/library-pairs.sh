#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
. "$(dirname "$0")/host.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
echo 'int main(void) { return 0; }' > main.c
cp main.c main.cpp

failed=0
check() {
    expected=$1
    shift
    if "$tonic" "$@" -### > out 2> log; then
        [ -z "$expected" ] && return 0
        echo "library-pairs: $* accepted" >&2
    else
        if [ -n "$expected" ] && grep -Fq -- "$expected" log; then return 0; fi
        echo "library-pairs: $* failed: $(head -n 1 log)" >&2
    fi
    failed=1
}

for arch in x86_64 aarch64; do
    target=$arch-macos
    darwin="unsupported runtime library 'libgcc' for platform 'darwin'"
    check "$darwin" cc -target "$target" -rtlib=libgcc -unwindlib=libunwind main.c
    check "$darwin" c++ -target "$target" --unwindlib=libunwind --rtlib=libgcc main.cpp
    for name in unknown ''; do
        check "unsupported runtime library '$name' for platform 'darwin'" cc -target "$target" "-rtlib=$name" main.c
    done
    standalone=
    skipped=
    if [ "$arch" = aarch64 ]; then
        standalone=$darwin
        skipped="unsupported runtime library 'unknown' for platform 'darwin'"
    fi
    check "$standalone" cc -target "$target" --rtlib=libgcc main.c
    check '' cc -target "$target" -rtlib=unknown -rtlib=platform -unwindlib=libunwind main.c
    check '' cc -target "$target" -rtlib=compiler-rt -unwindlib=unknown main.c
    check "$standalone" cc -target "$target" -rtlib=libgcc -unwindlib=libunwind -unwindlib=none main.c
    for option in -nostdlib -nodefaultlibs -c; do
        check "$skipped" cc -target "$target" "$option" -rtlib=unknown main.c
    done
    for abi in gnu musl none; do
        target=$arch-linux-$abi
        conflict='--rtlib=libgcc requires --unwindlib=libgcc'
        check "$conflict" cc -target "$target" -rtlib=platform -unwindlib=libunwind main.c
        check "$conflict" c++ -target "$target" --unwindlib=libunwind --rtlib=platform -stdlib=libc++ main.cpp
        check '' cc -target "$target" -rtlib=platform -unwindlib=libunwind -rtlib=compiler-rt main.c
        check '' cc -target "$target" -rtlib=platform -unwindlib=libunwind -unwindlib=libgcc main.c
        check '' cc -target "$target" --rtlib=libgcc main.c
        check '' cc -target "$target" -unwindlib=libunwind main.c
        for option in -nostdlib -nodefaultlibs -r -c; do
            check '' cc -target "$target" "$option" -rtlib=platform -unwindlib=libunwind main.c
        done
    done
done
for target in x86_64-windows-gnu aarch64-windows-gnu wasm32-freestanding wasm64-freestanding; do
    check '' cc -target "$target" -rtlib=platform -unwindlib=libunwind main.c
done
cat > throw.cpp <<'CPP'
#include <string>
int main() {
    try {
        throw std::string("caught");
    } catch (const std::string &message) {
        return message != "caught";
    }
}
CPP

mingw_link() {
    mode=$1
    source=$2
    shift 2
    label="$target $mode $*"
    if ! "$tonic" "$mode" -target "$target" "$@" "$source" -o pair.exe > out 2> log; then
        echo "library-pairs: $label failed to link: $(head -n 1 log)" >&2
        failed=1
    elif [ "$target" = "$host_arch-$host_os-gnu" ]; then
        if ./pair.exe; then
            echo "library-pairs: $label ran"
        else
            echo "library-pairs: $label failed to run" >&2
            failed=1
        fi
    fi
}

for target in x86_64-windows-gnu aarch64-windows-gnu; do
    for mode in cc c++; do
        case $mode in
            cc) source=main.c ;;
            c++) source=throw.cpp ;;
        esac
        mingw_link "$mode" "$source" -rtlib=libgcc -unwindlib=libunwind
        mingw_link "$mode" "$source" -rtlib=libgcc -unwindlib=unknown
        mingw_link "$mode" "$source" -rtlib=platform -unwindlib=unknown
    done
    for name in '' libgc; do
        check "invalid runtime library name" cc -target "$target" -rtlib=libgcc "-rtlib=$name" -unwindlib=unknown main.c
    done
    for name in libc++ libstdc++ platform; do
        check "invalid unwind library name" c++ -target "$target" -unwindlib=unknown "-stdlib=$name" main.cpp
    done
    check "invalid unwind library name" cc -target "$target" -rtlib=platform -rtlib=compiler-rt -unwindlib=unknown main.c
done
exit "$failed"
