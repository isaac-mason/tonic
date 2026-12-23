#!/bin/sh
# usage: thinlto-stack.sh TONIC [TARGET]; on a Linux host tonic segfaults in both links, clang in neither
set -eu
target=${2:-x86_64-linux-gnu}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
awk 'BEGIN { print "int g(int);\nint f(int x) {"; for (i = 0; i < 100; i++) printf "if (g(%d)) { x += g(x);\n", i; for (i = 0; i < 100; i++) printf "}"; print "\nreturn x; }" }' > "$work/nested.c"
awk 'BEGIN { print "int g(int);\nint f(int x) {"; for (i = 0; i < 2000; i++) printf "if (g(x + %d)) return %d;\n", i, i; print "return x; }" }' > "$work/returns.c"
failed=0
link() {
    name=$1
    shift
    "$tonic" cc -target "$target" "$@" -flto=thin -c "$work/$name.c" -o "$work/$name.o"
    status=0
    "$tonic" cc -target "$target" "$@" -flto=thin -shared "$work/$name.o" -o "$work/$name.so" || status=$?
    echo "$name $*: exit $status"
    [ "$status" -eq 0 ] || failed=1
}
tonic=$1
link nested -O0 -g
link returns -O2
exit "$failed"
