#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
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
#else
int main(void) {
    return run();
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
    printf '%s %s %s\n' "$target" "$(digest "$target.o")" "$(digest "$target.out")"
done

echo '-DHOST_CONFIG_WAS_READ=1' > clang.cfg
"$tonic" cc -target x86_64-linux-musl --config-system-dir=. -E -dM program.c > macros
if grep -q HOST_CONFIG_WAS_READ macros; then
    echo 'host clang.cfg changed the compilation' >&2
    exit 1
fi
"$tonic" cc -target x86_64-linux-gnu -### program.c 2> trace
grep -q '"--hash-style=gnu"' trace
if grep -Eq '"-z" "(now|relro)"' trace; then
    echo 'Linux distribution changed the linker options' >&2
    exit 1
fi

cat > message.m <<'SOURCE'
@interface Receiver
- (void)message;
@end
void send(Receiver *r) { [r message]; }
SOURCE
"$tonic" cc -target aarch64-macos.13.0 -c message.m -o message.o
"$tonic" cc -target aarch64-macos.13.0 -mlinker-version=1115 -c message.m -o pinned.o
cmp message.o pinned.o
printf 'aarch64-macos-objc %s\n' "$(digest message.o)"

awk 'BEGIN { for (i = 0; i < 128; ++i) print "int symbol_" i "(int x) { return x+" i "; }" }' > symbols.c
for format in zlib zstd; do
    "$tonic" cc -target x86_64-linux-musl -g "-gz=$format" -Werror=debug-compression-unavailable -c symbols.c -o symbols.o
    printf 'x86_64-linux-musl-%s %s\n' "$format" "$(digest symbols.o)"
done

echo 'int add(int a, int b) { return a + b; }' > add.c
check_ubsan_path() {
    source_path=$1
    expected=$2
    shift 2
    set -- cc -target x86_64-linux-musl -fsanitize=undefined -S -emit-llvm "$@" "$source_path" -o add.ll
    "$tonic" "$@"
    if ! grep -F '@.src =' add.ll | grep -Fq -e "c\"$expected/add.c\\00\"" -e "c\"$expected\\\\add.c\\00\""; then
        echo "UBSan did not map $source_path to $expected/add.c" >&2
        grep -F '@.src' add.ll >&2 || true
        "$tonic" "$@" -### >&2
        exit 1
    fi
}
check_ubsan_path "$PWD/add.c" .
if [ "$host_os" = windows ]; then
    # Git Bash may supply an 8.3 path while GetCurrentDirectoryW uses long names.
    mkdir 'long directory name'
    cp add.c 'long directory name/'
    cd 'long directory name'
    short=$(cygpath -ad . | tr '\\' '/')
    check_ubsan_path "$short/add.c" .
    check_ubsan_path "$short/add.c" user "-fdebug-prefix-map=$short=user"
fi
exit $status
