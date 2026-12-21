#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-windows-gnu aarch64-windows-gnu"

probe=$scratch/unwind-probe.cpp
printf 'int main() { return 0; }\n' >"$probe"

cache_archive() {
    found=$(find "$1/o" -type f -name libunwind.a 2>/dev/null)
    if [ -z "$found" ]; then
        echo "cache-unwind: no cached libunwind.a under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-unwind: multiple cached libunwind.a files under $1/o: $found" >&2
        exit 1
    fi
    printf '%s\n' "$found"
}

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
cxx1=$out/cxx1
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" c++ -target x86_64-linux-gnu -O2 "$programs/cxx.cpp" -o "$cxx1" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" libunwind.a)" 1 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" libunwind.a)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$cxx1")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" c++ -target x86_64-linux-gnu -O2 "$programs/cxx.cpp" -o "$cxx1" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" libunwind.a)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" libunwind.a)" 1 hit "$scratch/second.trace"
if [ "$(digest "$cxx1")" != "$first_hash" ]; then
    echo "cache-unwind: warm link changed the program bytes" >&2
    exit 1
fi
archive1=$(cache_archive "$cache1")
case $archive1 in
"$cache1"/o/*/libunwind.a) ;;
*)
    echo "cache-unwind: cached archive is not under o/<digest>/libunwind.a: $archive1" >&2
    exit 1
    ;;
esac
echo "case 1: cold build 1, warm hit 0 builds, identical program bytes"

# 2. Every target builds once through the cache.
for target in $targets; do
    cache_t=$scratch/cache-matrix-$target
    extension=
    extra=
    case $target in
    *windows*) extension=.exe ;;
    esac
    case $target in
    *-linux-musl) extra=-dynamic ;;
    esac
    matrix_out=$out/cxx-$target$extension
    TONIC_GLOBAL_CACHE_DIR=$cache_t TONIC_CACHE_TRACE=1 \
        "$tonic" c++ -target "$target" -O2 $extra "$programs/cxx.cpp" -o "$matrix_out" 2>"$scratch/matrix-$target.trace"
    expect_count "matrix $target first link builds" "$(count_builds_of "$scratch/matrix-$target.trace" libunwind.a)" 1 build "$scratch/matrix-$target.trace"
    expect_count "matrix $target first link hits" "$(count_hits_of "$scratch/matrix-$target.trace" libunwind.a)" 0 hit "$scratch/matrix-$target.trace"
    matrix_hash=$(digest "$matrix_out")
    TONIC_GLOBAL_CACHE_DIR=$cache_t TONIC_CACHE_TRACE=1 \
        "$tonic" c++ -target "$target" -O2 $extra "$programs/cxx.cpp" -o "$matrix_out" 2>"$scratch/matrix-$target-warm.trace"
    expect_count "matrix $target warm link builds" "$(count_builds_of "$scratch/matrix-$target-warm.trace" libunwind.a)" 0 build "$scratch/matrix-$target-warm.trace"
    expect_count "matrix $target warm link hits" "$(count_hits_of "$scratch/matrix-$target-warm.trace" libunwind.a)" 1 hit "$scratch/matrix-$target-warm.trace"
    if [ "$(digest "$matrix_out")" != "$matrix_hash" ]; then
        echo "cache-unwind: target $target warm link changed the program bytes" >&2
        exit 1
    fi
    cache_archive "$cache_t" >/dev/null
done
echo "case 2: all six targets built"

# 3. A changed staged source rebuilds once; a moved install still hits.
cache3=$scratch/cache3
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" c++ -target x86_64-linux-gnu "$probe" -o "$out/probe3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" libunwind.a)" 1 build "$scratch/c3-first.trace"
printf '\n// cache-unwind source change\n' >>"$install/lib/llvm/libunwind/src/Unwind-sjlj.c"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" c++ -target x86_64-linux-gnu "$probe" -o "$out/probe3" 2>"$scratch/c3-source.trace"
expect_count "case 3 source rebuild builds" "$(count_builds_of "$scratch/c3-source.trace" libunwind.a)" 1 build "$scratch/c3-source.trace"
expect_count "case 3 source rebuild hits" "$(count_hits_of "$scratch/c3-source.trace" libunwind.a)" 0 hit "$scratch/c3-source.trace"
source_hash=$(digest "$out/probe3")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" c++ -target x86_64-linux-gnu "$probe" -o "$out/probe3-moved" 2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds_of "$scratch/c3-moved.trace" libunwind.a)" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits_of "$scratch/c3-moved.trace" libunwind.a)" 1 hit "$scratch/c3-moved.trace"
if [ "$(digest "$out/probe3-moved")" != "$source_hash" ]; then
    echo "cache-unwind: moved install changed the program bytes" >&2
    exit 1
fi
echo "case 3: source edit rebuilt once, moved install hit"

# 4. Four simultaneous links on a cold cache build once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" c++ -target x86_64-linux-gnu "$probe" -o "$out/race$index" \
            2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
race_hash=
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-unwind: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    if [ -z "$race_hash" ]; then
        race_hash=$(digest "$out/race$index")
    elif [ "$(digest "$out/race$index")" != "$race_hash" ]; then
        echo "cache-unwind: race link $index bytes differ" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" libunwind.a)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" libunwind.a)))
done
if [ "$builds" -ne 1 ] || [ "$hits" -ne 3 ]; then
    echo "cache-unwind: four race links had $builds builds and $hits hits, expected 1 and 3" >&2
    exit 1
fi
echo "case 4: four race links built libunwind.a once and hit three times"

# 5. Lazy commands succeed with an unusable cache root; an unwritable root fails a link.
check_lazy_commands x86_64-linux-gnu "$hello_source"
echo "case 5a: --version, -###, -E, -S, -c and -r succeeded without creating the cache"
rm -f "$unwritable"
: >"$unwritable"
out5=$scratch/unwritable-out
rm -rf "$out5"
mkdir -p "$out5"
if TONIC_GLOBAL_CACHE_DIR=$unwritable "$tonic" c++ -target x86_64-linux-gnu "$probe" -o "$out5/probe" \
    >"$out5/stdout" 2>"$unwritable_stderr"; then
    echo "cache-unwind: link with unwritable cache root succeeded" >&2
    exit 1
fi
for needed in ": failed to build lib" "$unwritable" TONIC_GLOBAL_CACHE_DIR x86_64-linux-gnu; do
    if ! grep -F -q -- "$needed" "$unwritable_stderr"; then
        echo "cache-unwind: unwritable cache error missing '$needed':" >&2
        cat "$unwritable_stderr" >&2
        exit 1
    fi
done
echo "case 5b: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 6. Links across gnu, windows and macos still succeed alongside cached libunwind.
case6_cache=$scratch/case6-cache
mkdir -p "$case6_cache"
out6=$scratch/out6
mkdir -p "$out6"
export TONIC_GLOBAL_CACHE_DIR=$case6_cache
cd "$out6"
"$tonic" cc -target x86_64-linux-gnu -O2 "$programs/hello.c" -o hello-gnu
"$tonic" cc -target aarch64-windows-gnu -O2 "$programs/hello.c" -o hello-win.exe
"$tonic" c++ -target x86_64-macos -O2 "$programs/cxx.cpp" -o cxx-macos
unset TONIC_GLOBAL_CACHE_DIR
cd "$scratch"
echo "case 6: gnu, windows and macos links succeeded"

# 7. Shell syntax and optional cache and piece-runner suites.
sh -n "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh" "$here/cache-unwind.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 7: bootstrap, stage-pieces and cache-unwind syntax ok"
echo "cache-unwind: PASS"
