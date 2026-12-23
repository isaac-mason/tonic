#!/bin/sh
# usage: thinlto-stack.sh TONIC [TARGET]; on a Linux host tonic segfaults in the link, clang does not
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
{
    echo 'int g(int);'
    echo 'int f(int x) {'
    awk 'BEGIN { for (i = 0; i < 250; i++) printf "if (g(%d)) { x += g(x);\n", i; for (i = 0; i < 250; i++) printf "}"; print "" }'
    echo 'return x; }'
} > "$work/nested.c"
"$1" cc -target "${2:-x86_64-linux-gnu}" -O2 -flto=thin -c "$work/nested.c" -o "$work/nested.o"
status=0
"$1" cc -target "${2:-x86_64-linux-gnu}" -O2 -flto=thin -shared "$work/nested.o" -o "$work/nested.so" || status=$?
echo "link: exit $status"
exit "$status"
