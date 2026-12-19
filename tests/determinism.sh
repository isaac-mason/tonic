#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

cat > program.c <<'SOURCE'
typedef unsigned long long word;

static word fold(word value) {
    word total = 0;
    for (word i = 0; i < 64; i++) {
        total += (value >> i) * (i + 1);
    }
    return total;
}

word entry_value = 42;

#if defined(__wasm__)
__attribute__((export_name("run"))) int run(void) {
    return (int)fold(entry_value);
}
#else
int run(void) {
    return (int)fold(entry_value);
}

#if defined(__linux__)
void _start(void) {
    for (;;) {
        run();
    }
}
#elif defined(__APPLE__)
int main(void) {
    return run();
}
#else
void mainCRTStartup(void) {
    for (;;) {
        run();
    }
}
#endif
#endif
SOURCE

targets="x86_64-linux-none aarch64-linux-none x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu wasm32-freestanding wasm64-freestanding"
status=0

for target in $targets; do
    "$tonic" cc -target "$target" -O2 -c program.c -o "$target.o"
    if ! "$tonic" cc -target "$target" -O2 program.c -o "$target.out"; then
        echo "$target: link failed"
        status=1
        continue
    fi
    printf '%s %s %s\n' "$target" "$(shasum -a 256 < "$target.o" | cut -d' ' -f1)" "$(shasum -a 256 < "$target.out" | cut -d' ' -f1)"
done

exit $status
