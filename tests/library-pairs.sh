#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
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
done
exit "$failed"
