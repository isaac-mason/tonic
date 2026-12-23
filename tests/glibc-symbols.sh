#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

fail() {
    echo "glibc-symbols: $*" >&2
    exit 1
}

link() {
    "$tonic" cc -target "$1" "$2.c" -o program -lm -lpthread 2> log
}

links() {
    link "$1" "$2" || fail "$1 does not link $2: $(cat log)"
}

refuses() {
    if link "$1" "$2"; then
        fail "$1 links $2, which that glibc does not"
    fi
    grep -q "undefined symbol: ${3:-$2}" log || fail "$1 refuses $2 for another reason: $(cat log)"
}

for symbol in pow10 cfree malloc_get_state sys_errlist clnt_create __exp_finite getpid; do
    printf 'extern char %s[]; int main(void) { return %s[0]; }\n' "$symbol" "$symbol" > "$symbol.c"
done

link x86_64-linux-gnu.9.99 getpid && fail "x86_64-linux-gnu.9.99 was accepted"
newest=$(sed -n 's/.* 2\.2\.5 to \(2\.[0-9]*\).*/\1/p' log)
[ -n "$newest" ] || fail "x86_64-linux-gnu.9.99: $(cat log)"

for arch in x86_64 aarch64; do
    case $arch in
        x86_64) oldest=2.2.5 first=2.2.5 ;;
        aarch64) oldest=2.17 first=2.17 ;;
    esac
    while read -r symbol last hidden; do
        links "$arch-linux-gnu.$last" "$symbol"
        refuses "$arch-linux-gnu.$hidden" "$symbol"
        refuses "$arch-linux-gnu.$newest" "$symbol"
    done <<'EOF'
pow10 2.26 2.27
cfree 2.25 2.26
malloc_get_state 2.24 2.25
sys_errlist 2.31 2.32
clnt_create 2.31 2.32
__exp_finite 2.30 2.31
EOF
    refuses "$arch-linux-gnu" pow10

    cat > hidden.c <<EOF
__asm__(".symver old_pow10, pow10@GLIBC_$first");
double old_pow10(double);
int main(void) { return old_pow10(1) == 10; }
EOF
    cat > moved.c <<EOF
__asm__(".symver old_create, pthread_create@GLIBC_$first");
int old_create(void *, void *, void *(*)(void *), void *);
int main(void) { return old_create(0, 0, 0, 0) == 0; }
EOF
    cat > removed.c <<EOF
__asm__(".symver old_state, malloc_get_state@GLIBC_$first");
void *old_state(void);
int main(void) { return old_state() == 0; }
EOF
    links "$arch-linux-gnu.2.26" hidden
    links "$arch-linux-gnu.$newest" hidden
    links "$arch-linux-gnu.2.33" moved
    links "$arch-linux-gnu.2.34" moved
    links "$arch-linux-gnu.2.33" removed
    refuses "$arch-linux-gnu.2.34" removed "malloc_get_state@GLIBC_$first"

    for version in "$oldest" "$newest"; do
        links "$arch-linux-gnu.$version" getpid
    done
    for version in 2.1 2.31.1 "2.$((${newest#2.} + 1))" 2.99 9.99; do
        if link "$arch-linux-gnu.$version" getpid; then
            fail "$arch-linux-gnu.$version was accepted"
        fi
        grep -q "$oldest to $newest" log || fail "$arch-linux-gnu.$version: $(cat log)"
    done
done
cat > library.cpp <<'EOF'
#include <filesystem>
#include <string>
thread_local std::string name = "copy";
int main(int, char **argv) { return !std::filesystem::copy_file(argv[0], name); }
EOF
for arch in x86_64 aarch64; do
    "$tonic" c++ -target "$arch-linux-gnu.2.17" library.cpp -o program 2> log ||
        fail "$arch-linux-gnu.2.17 does not link C++: $(cat log)"
done
while read -r header last first; do
    printf '#include <%s>\n' "$header" > header.c
    for arch in x86_64 aarch64; do
        "$tonic" cc -target "$arch-linux-gnu.$first" -fsyntax-only header.c 2> log ||
            fail "$arch-linux-gnu.$first refuses $header: $(cat log)"
        if "$tonic" cc -target "$arch-linux-gnu.$last" -fsyntax-only header.c 2> log; then
            fail "$arch-linux-gnu.$last accepts $header, which that glibc does not have"
        fi
        grep -q "$header did not exist before glibc $first" log ||
            fail "$arch-linux-gnu.$last refuses $header for another reason: $(cat log)"
    done
done <<'EOF'
threads.h 2.27 2.28
sys/single_threaded.h 2.31 2.32
EOF
for step in -c -E -fsyntax-only; do
    if "$tonic" cc -target aarch64-linux-gnu.2.16 "$step" getpid.c > /dev/null 2> log; then
        fail "aarch64-linux-gnu.2.16 was accepted with $step"
    fi
    grep -q "2.17 to $newest" log || fail "aarch64-linux-gnu.2.16 $step: $(cat log)"
done
echo 'glibc symbols passed'
