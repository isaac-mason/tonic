#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

targets="x86_64-linux-none aarch64-linux-none x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu wasm32-freestanding wasm64-freestanding"

cat >"$scratch/bare.c" <<'SOURCE'
void _start(void) {
    for (;;) {
    }
}
SOURCE
cat >"$scratch/wasm.c" <<'SOURCE'
__attribute__((export_name("run"))) int run(void) {
    return 42;
}
SOURCE
cat >"$scratch/hosted.c" <<'SOURCE'
int main(void) {
    return 42;
}
SOURCE

cache_archive() {
    found=$(find "$1/o" -type f -name libcompiler_rt.a 2>/dev/null)
    if [ -z "$found" ]; then
        echo "cache-builtins: no cached libcompiler_rt.a under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-builtins: multiple cached libcompiler_rt.a files under $1/o: $found" >&2
        exit 1
    fi
    printf '%s\n' "$found"
}

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
bare=$out/bare
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$bare" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" libcompiler_rt.a)" 1 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" libcompiler_rt.a)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$bare")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$bare" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" libcompiler_rt.a)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" libcompiler_rt.a)" 1 hit "$scratch/second.trace"
if [ "$(digest "$bare")" != "$first_hash" ]; then
    echo "cache-builtins: warm link changed the program bytes" >&2
    exit 1
fi
archive1=$(cache_archive "$cache1")
case $archive1 in
"$cache1"/o/*) ;;
*)
    echo "cache-builtins: cached archive is not under $cache1/o: $archive1" >&2
    exit 1
    ;;
esac
echo "case 1: cold build 1, warm hit 0 builds, identical program bytes"

# 2. Every target links and its archive is cached.
for target in $targets; do
    case $target in
    *-linux-none) source=$scratch/bare.c; extra= ;;
    *-freestanding) source=$scratch/wasm.c; extra=-Wl,--export=run ;;
    *) source=$scratch/hosted.c; extra= ;;
    esac
    cachedir=$scratch/cache-$target
    program=$out/program-$target
    TONIC_GLOBAL_CACHE_DIR=$cachedir TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" $extra "$source" -o "$program" 2>"$scratch/trace-$target"
    if grep -q 'warning:' "$scratch/trace-$target"; then
        echo "cache-builtins: building libcompiler_rt.a for $target printed warnings" >&2
        grep 'warning:' "$scratch/trace-$target" >&2
        exit 1
    fi
    cache_archive "$cachedir" >/dev/null
    if [ "$target" = "$host_arch-$host_os" ]; then
        set +e
        "$program"
        status=$?
        set -e
        if [ "$status" -ne 42 ]; then
            echo "cache-builtins: native $target returned $status, expected 42" >&2
            exit 1
        fi
        echo "case 2 $target ran natively with exit 42"
    fi
    if [ "$target" = x86_64-linux-musl ] && command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1; then
        set +e
        docker run --rm --platform linux/amd64 -v "$scratch:$scratch" alpine:3.20 "$program"
        status=$?
        set -e
        if [ "$status" -ne 42 ]; then
            echo "cache-builtins: docker linux/amd64 x86_64-linux-musl returned $status, expected 42" >&2
            exit 1
        fi
        echo "case 2 docker linux/amd64 x86_64-linux-musl: exit 42"
    fi
done

# 3. A changed staged source rebuilds once; a moved install still hits.
cache3=$scratch/cache3
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$out/bare3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" libcompiler_rt.a)" 1 build "$scratch/c3-first.trace"
archive3=$(cache_archive "$cache3")
printf '\n/* cache-builtins source change */\n' >>"$install/lib/llvm/compiler-rt/lib/builtins/absvdi2.c"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$out/bare3" 2>"$scratch/c3-source.trace"
expect_count "case 3 source rebuild builds" "$(count_builds_of "$scratch/c3-source.trace" libcompiler_rt.a)" 1 build "$scratch/c3-source.trace"
expect_count "case 3 source rebuild hits" "$(count_hits_of "$scratch/c3-source.trace" libcompiler_rt.a)" 0 hit "$scratch/c3-source.trace"
if [ "$(find "$cache3/o" -type f -name libcompiler_rt.a | wc -l | tr -d ' ')" -ne 2 ]; then
    echo "cache-builtins: source edit did not create a second cache entry" >&2
    exit 1
fi
source_hash=$(digest "$out/bare3")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$out/bare3-moved" 2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds_of "$scratch/c3-moved.trace" libcompiler_rt.a)" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits_of "$scratch/c3-moved.trace" libcompiler_rt.a)" 1 hit "$scratch/c3-moved.trace"
if [ "$(digest "$out/bare3-moved")" != "$source_hash" ]; then
    echo "cache-builtins: moved install changed the program bytes" >&2
    exit 1
fi
echo "case 3: source edit rebuilt once, moved install hit"

# 4. Four simultaneous cold links build once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$out/race$index" \
            2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-builtins: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    if [ "$(digest "$out/race$index")" != "$first_hash" ]; then
        echo "cache-builtins: race link $index bytes differ" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" libcompiler_rt.a)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" libcompiler_rt.a)))
done
if [ "$builds" -ne 1 ] || [ "$hits" -ne 3 ]; then
    echo "cache-builtins: four race links had $builds builds and $hits hits, expected 1 and 3" >&2
    exit 1
fi
echo "case 4: four race links built once"

# 5. Commands that never link succeed with an unusable cache root.
check_lazy_commands x86_64-linux-none "$scratch/bare.c"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

check_unwritable_cache libcompiler_rt.a x86_64-linux-none "$scratch/bare.c"
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 7. Other families' links still succeed alongside cached builtins.
fresh=$scratch/cache-other
TONIC_GLOBAL_CACHE_DIR=$fresh \
    "$tonic" cc -target x86_64-linux-gnu "$scratch/hosted.c" -o "$out/hosted-gnu"
echo "case 7: glibc link succeeded alongside cached builtins"

# 7. Shell syntax and optional cache and piece-runner suites.
sh -n "$here/cache-builtins.sh" "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: bootstrap and stage-pieces syntax ok"
echo "cache-builtins: PASS"
