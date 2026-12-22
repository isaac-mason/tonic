#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
host=${2:-}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

failures=0
fail() {
    echo "mingw-libc: $*" >&2
    failures=$((failures + 1))
}

cat > math.c <<'EOS'
#include <math.h>
#include <stdlib.h>
#include <string.h>

volatile long double one = 1.0L;
volatile long double half = 0.5L;

static int near(long double a, long double b) { return fabsl(a - b) < 1e-9L; }

int main(void) {
    char *copy = strndup("tonic", 3);
    if (!copy || strcmp(copy, "ton")) return 1;
    free(copy);
    if (!near(sinl(one) * sinl(one) + cosl(one) * cosl(one), 1.0L)) return 2;
    if (!near(tanl(one), sinl(one) / cosl(one))) return 3;
    if (!near(sqrtl(one + one) * sqrtl(one + one), 2.0L)) return 4;
    if (ceill(half) != 1.0L || floorl(half) != 0.0L || truncl(-half) != 0.0L || roundl(half) != 1.0L) return 5;
    if (fmaxl(one, half) != 1.0L || fminl(one, half) != 0.5L || fmodl(one, half) != 0.0L) return 6;
    return 0;
}
EOS
cat > protected.c <<'EOS'
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    char buffer[16];
    strncpy(buffer, argc > 1 ? argv[1] : "tonic", sizeof buffer - 1);
    buffer[sizeof buffer - 1] = 0;
    return strlen(buffer) == 0;
}
EOS
cat > fortified.c <<'EOS'
#include <string.h>

int main(void) {
    static char source[8] = "tonic";
    char *volatile text = source;
    volatile size_t length = sizeof source;
    char copied[8];
    char moved[8];
    strcpy(copied, text);
    memcpy(moved, text, length);
    return strcmp(copied, moved) != 0;
}
EOS
cat > headers.c <<'EOS'
#include <corecrt_wio.h>
#include <windows.h>
#include <pthread.h>
int main(void) { return 0; }
EOS

for target in x86_64-windows-gnu aarch64-windows-gnu; do
    for program in "math -O0 -fno-builtin" "math -O2" "protected -fstack-protector-all" "fortified -O2 -D_FORTIFY_SOURCE=2" "headers -O0"; do
        set -- $program
        name=$1
        shift
        if ! "$tonic" cc -target "$target" "$name.c" "$@" -o "$name.exe" 2> log; then
            fail "$target $program: $(head -n 3 log)"
        elif [ "$host" = "${target%-gnu}" ] && ! "./$name.exe"; then
            fail "$target $program: wrong result"
        fi
    done
done

[ "$failures" = 0 ] || exit 1
echo "mingw-libc: PASS"
