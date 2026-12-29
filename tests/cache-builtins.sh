#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

bare="$scratch/bare.c"
cat > "$bare" <<'SOURCE'
void _start(void) {
    for (;;) {
    }
}
SOURCE
cat > "$scratch/wasm.c" <<'SOURCE'
__attribute__((export_name("run"))) int run(void) {
    return 42;
}
SOURCE
cat > "$scratch/hosted.c" <<'SOURCE'
int main(void) {
    return 42;
}
SOURCE

for target in x86_64-linux-none aarch64-linux-none x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu wasm32-freestanding wasm64-freestanding; do
    case $target in
    x86_64-linux-none)
        cold_links "$target" 1 libcompiler_rt.a cc -target "$target" "$bare"
        cat "$out/$target"-?/trace > "$out/$target/trace"
        ;;
    *-linux-none) cached_link "$target" cc -target "$target" "$bare" ;;
    *-freestanding) cached_link "$target" cc -target "$target" -Wl,--export=run "$scratch/wasm.c" ;;
    *) cached_link "$target" cc -target "$target" "$scratch/hosted.c" ;;
    esac
    if grep -q 'warning:' "$out/$target/trace"; then
        echo "cache-builtins: building libcompiler_rt.a for $target printed warnings" >&2
        grep 'warning:' "$out/$target/trace" >&2
        exit 1
    fi
    expect_pieces "$target" 1 0 libcompiler_rt.a
    case $target in
    *-freestanding) continue ;;
    *-none) check_no_cache "$target" "$bare" ;;
    *) check_no_cache "$target" "$hello_source" ;;
    esac
    case $target in
    "$host_arch-macos" | "$host_arch-linux-musl" | "$host_arch-windows-gnu")
        if [ "$(target_os "$target")" = "$host_os" ]; then
            status=0
            "$out/$target/program.exe" || status=$?
            if [ "$status" -ne 42 ]; then
                echo "cache-builtins: $target returned $status, expected 42" >&2
                exit 1
            fi
            echo "$target: returned 42"
        fi
        ;;
    esac
done
echo "links: every target builds libcompiler_rt.a once, without a warning, and only to link"

printf '\n/* cache-builtins source change */\n' >> "$install/lib/llvm/compiler-rt/lib/builtins/absvdi2.c"
cached_link edited cc -target x86_64-linux-none "$bare"
expect_pieces edited 1 0 libcompiler_rt.a
echo "edited: a change to absvdi2.c rebuilds libcompiler_rt.a"

move_install whole
moved_link edited libcompiler_rt.a cc -target x86_64-linux-none "$bare"
check_unwritable_cache x86_64-linux-none "failed to build libcompiler_rt.a: " "$bare"
echo "cache-builtins: PASS"
