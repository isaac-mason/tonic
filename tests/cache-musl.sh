#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

musl_pieces="crt1.o rcrt1.o Scrt1.o libc.a libc_pic.a libc.so"

cache_output() {
    found=$(find "$1/o" -type f -name "$2" 2>/dev/null)
    if [ -z "$found" ]; then
        echo "cache-musl: no cached $2 under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-musl: multiple cached $2 files under $1/o: $found" >&2
        exit 1
    fi
    printf '%s\n' "$found"
}

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
hello=$out/hello
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" $musl_pieces)" 2 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" $musl_pieces)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" $musl_pieces)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" $musl_pieces)" 2 hit "$scratch/second.trace"
if [ "$(digest "$hello")" != "$first_hash" ]; then
    echo "cache-musl: warm link changed the program bytes" >&2
    exit 1
fi
archive1=$(cache_output "$cache1" libc.a)
cache_output "$cache1" crt1.o >/dev/null
echo "case 1: cold builds 2, warm hits 2, identical program bytes"

if command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1; then
    docker_output=$(docker run --rm --platform linux/amd64 -v "$scratch:$scratch" alpine:3.20 "$hello")
    if [ "$docker_output" != "hello" ]; then
        echo "cache-musl: docker linux/amd64 printed '$docker_output', expected hello" >&2
        exit 1
    fi
    echo "case 1 docker linux/amd64: hello"
else
    echo "case 1 docker linux/amd64: skipped (Docker not running)"
fi

# 2. Delete and relink without building; four simultaneous links build once.
cache2=$scratch/cache2
hello2=$out/hello2
TONIC_GLOBAL_CACHE_DIR=$cache2 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello2" 2>"$scratch/c2-first.trace"
expect_count "case 2 first link builds" "$(count_builds_of "$scratch/c2-first.trace" $musl_pieces)" 2 build "$scratch/c2-first.trace"
archive2=$(cache_output "$cache2" libc.a)
crt2=$(cache_output "$cache2" crt1.o)
rm -f "$hello2"
TONIC_GLOBAL_CACHE_DIR=$cache2 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello2" 2>"$scratch/c2-relink.trace"
expect_count "case 2 relink builds" "$(count_builds_of "$scratch/c2-relink.trace" $musl_pieces)" 0 build "$scratch/c2-relink.trace"
expect_count "case 2 relink hits" "$(count_hits_of "$scratch/c2-relink.trace" $musl_pieces)" 2 hit "$scratch/c2-relink.trace"
if [ "$(cache_output "$cache2" libc.a)" != "$archive2" ] || [ "$(cache_output "$cache2" crt1.o)" != "$crt2" ]; then
    echo "cache-musl: relink changed the cached paths" >&2
    exit 1
fi
if [ "$(digest "$hello2")" != "$first_hash" ]; then
    echo "cache-musl: relinked program bytes differ" >&2
    exit 1
fi

cache2r=$scratch/cache2r
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache2r TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/race$index" \
            2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-musl: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    if [ "$(digest "$out/race$index")" != "$first_hash" ]; then
        echo "cache-musl: race link $index bytes differ" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" $musl_pieces)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" $musl_pieces)))
done
if [ "$builds" -ne 2 ] || [ "$hits" -ne 6 ]; then
    echo "cache-musl: four race links had $builds builds and $hits hits, expected 2 and 6" >&2
    exit 1
fi
archive2r=$(cache_output "$cache2r" libc.a)
echo "case 2: relink hit, four race links built $archive2r once"

# 3. Every request on both targets links.
for target in x86_64-linux-musl aarch64-linux-musl; do
    cache3=$scratch/cache3-$target
    TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O2 "$hello_source" -o "$out/links-static-$target" \
        2>"$scratch/c3-$target-static.trace"
    expect_count "case 3 $target static builds" "$(count_builds_of "$scratch/c3-$target-static.trace" $musl_pieces)" 2 build "$scratch/c3-$target-static.trace"
    TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O2 -fPIE -pie "$hello_source" -o "$out/links-pie-$target" \
        2>"$scratch/c3-$target-pie.trace"
    expect_count "case 3 $target static pie builds" "$(count_builds_of "$scratch/c3-$target-pie.trace" $musl_pieces)" 2 build "$scratch/c3-$target-pie.trace"
    TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O2 -dynamic "$hello_source" -o "$out/links-dynamic-$target" \
        2>"$scratch/c3-$target-dynamic.trace"
    expect_count "case 3 $target dynamic builds" "$(count_builds_of "$scratch/c3-$target-dynamic.trace" $musl_pieces)" 1 build "$scratch/c3-$target-dynamic.trace"
    expect_count "case 3 $target dynamic hits" "$(count_hits_of "$scratch/c3-$target-dynamic.trace" $musl_pieces)" 1 hit "$scratch/c3-$target-dynamic.trace"
    TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O2 -fPIE -pie -dynamic "$hello_source" -o "$out/links-dynamic-pie-$target" \
        2>"$scratch/c3-$target-dynamic-pie.trace"
    expect_count "case 3 $target dynamic pie builds" "$(count_builds_of "$scratch/c3-$target-dynamic-pie.trace" $musl_pieces)" 1 build "$scratch/c3-$target-dynamic-pie.trace"
    expect_count "case 3 $target dynamic pie hits" "$(count_hits_of "$scratch/c3-$target-dynamic-pie.trace" $musl_pieces)" 1 hit "$scratch/c3-$target-dynamic-pie.trace"
    for piece in crt1.o rcrt1.o Scrt1.o libc.a libc_pic.a libc.so; do
        cache_output "$cache3" "$piece" >/dev/null
    done
done

# 4. A changed staged header rebuilds once; a moved install still hits.
cache4=$scratch/cache4
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4" 2>"$scratch/c4-first.trace"
expect_count "case 4 first link builds" "$(count_builds_of "$scratch/c4-first.trace" $musl_pieces)" 2 build "$scratch/c4-first.trace"
printf '\n/* cache-musl header change */\n' >>"$install/lib/libc/musl/include/stdio.h"
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4" 2>"$scratch/c4-header.trace"
expect_count "case 4 header rebuild builds" "$(count_builds_of "$scratch/c4-header.trace" $musl_pieces)" 2 build "$scratch/c4-header.trace"
expect_count "case 4 header rebuild hits" "$(count_hits_of "$scratch/c4-header.trace" $musl_pieces)" 0 hit "$scratch/c4-header.trace"
header_hash=$(digest "$out/hello4")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4-moved" 2>"$scratch/c4-moved.trace"
expect_count "case 4 moved link builds" "$(count_builds_of "$scratch/c4-moved.trace" $musl_pieces)" 0 build "$scratch/c4-moved.trace"
expect_count "case 4 moved link hits" "$(count_hits_of "$scratch/c4-moved.trace" $musl_pieces)" 2 hit "$scratch/c4-moved.trace"
if [ "$(digest "$out/hello4-moved")" != "$header_hash" ]; then
    echo "cache-musl: moved install changed the program bytes" >&2
    exit 1
fi
echo "case 4: header edit rebuilt both affected pieces, moved install hit"

# 5. Commands that never link with libc succeed with an unusable cache root.
check_lazy_commands x86_64-linux-musl "$hello_source"
check_lazy_commands aarch64-linux-musl "$hello_source"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# 6. An unwritable cache root fails a real link with a full diagnostic.
check_unwritable_cache ": failed to build lib" x86_64-linux-musl "$hello_source"
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"
check_unwritable_cache ": failed to build lib" aarch64-linux-musl "$hello_source"

# 7. Other families' links still succeed alongside the cached musl pieces.
case7_cache=$scratch/case7-cache
export TONIC_GLOBAL_CACHE_DIR=$case7_cache
out7=$scratch/out7
mkdir -p "$out7"
cd "$out7"
for target in x86_64-linux-musl aarch64-linux-musl; do
    "$tonic" cc -target "$target" -O2 "$programs/hello.c" -o "hello-$target"
    "$tonic" cc -target "$target" -O2 "$programs/threads.c" -o "threads-$target"
    "$tonic" c++ -target "$target" -O2 "$programs/cxx.cpp" -o "cxx-$target"
    "$tonic" cc -target "$target" -O2 -g "$programs/hello.c" -o "hello-debug-$target"
    "$tonic" cc -target "$target" -O2 -fPIC -shared "$programs/library.c" -o "library-$target.so"
    "$tonic" cc -target "$target" -O2 -dynamic "$programs/use_library.c" "library-$target.so" -o "use-library-$target"
    "$tonic" cc -target "$target" -O2 -fPIE -pie "$programs/hello.c" -o "pie-$target"
done
unset TONIC_GLOBAL_CACHE_DIR
cd "$scratch"
for target in x86_64-linux-musl aarch64-linux-musl; do
    for piece in crt1.o rcrt1.o Scrt1.o libc.a libc_pic.a libc.so; do
        if [ -e "$install/lib/$target/$piece" ]; then
            echo "cache-musl: shipped $target/$piece was restored" >&2
            exit 1
        fi
    done
done
echo "case 7: both musl targets linked with cached pieces and other families"

# 8. Shell syntax and optional cache and piece-runner suites.
sh -n "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh" "$here/cache-musl.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: bootstrap and stage-pieces syntax ok"
echo "cache-musl: PASS"
