#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"
names="libclang_rt.ubsan_standalone.a libclang_rt.ubsan_standalone_cxx.a"

build_seconds() {
    _bs_trace=$1
    _bs_name=$2
    while read -r _bs_digest _bs_action _bs_dir _bs_seconds; do
        if [ "$_bs_action" = build ] && [ -f "$_bs_dir/$_bs_name" ]; then
            printf '%s\n' "$_bs_seconds"
            return 0
        fi
    done < "$_bs_trace"
    printf '%s\n' hit
}

cached_piece() {
    _cp_trace=$1
    _cp_name=$2
    _cp_found=
    while read -r _cp_digest _cp_action _cp_dir _cp_rest; do
        if [ -f "$_cp_dir/$_cp_name" ]; then
            if [ -n "$_cp_found" ] && [ "$_cp_found" != "$_cp_dir/$_cp_name" ]; then
                echo "cache-ubsan: trace names two $_cp_name files" >&2
                exit 1
            fi
            _cp_found=$_cp_dir/$_cp_name
        fi
    done < "$_cp_trace"
    if [ -z "$_cp_found" ]; then
        echo "cache-ubsan: trace has no cached $_cp_name" >&2
        cat "$_cp_trace" >&2
        exit 1
    fi
    printf '%s\n' "$_cp_found"
}

# 1. Cold link builds each requested piece once, then a warm hit with identical bytes.
cache1=$scratch/cache1
hello=$out/ubsan-c
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl -O0 -g -fsanitize=undefined "$programs/ubsan.c" -o "$hello" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" $names)" 1 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" $names)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
standalone1=$(cached_piece "$scratch/first.trace" libclang_rt.ubsan_standalone.a)
case $standalone1 in
"$cache1"/o/*/libclang_rt.ubsan_standalone.a) ;;
*)
    echo "cache-ubsan: cached archive outside o/<digest>: $standalone1" >&2
    exit 1
    ;;
esac
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl -O0 -g -fsanitize=undefined "$programs/ubsan.c" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" $names)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" $names)" 1 hit "$scratch/second.trace"
if [ "$(digest "$hello")" != "$first_hash" ]; then
    echo "cache-ubsan: warm link changed the program bytes" >&2
    exit 1
fi
echo "case 1: cold build 1 ($(build_seconds "$scratch/first.trace" libclang_rt.ubsan_standalone.a)s), warm hit 0 builds, identical program bytes"

# 2. Every request for every hosted target links.
for target in $targets; do
    if [ "$target" = x86_64-linux-musl ]; then
        c_builds=0
        c_hits=1
    else
        c_builds=1
        c_hits=0
    fi
    c_out=$out/ubsan-c-$target
    TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O0 -g -fsanitize=undefined "$programs/ubsan.c" -o "$c_out" 2>"$scratch/c-$target.trace"
    expect_count "case 2 $target C builds" "$(count_builds_of "$scratch/c-$target.trace" $names)" "$c_builds" build "$scratch/c-$target.trace"
    expect_count "case 2 $target C hits" "$(count_hits_of "$scratch/c-$target.trace" $names)" "$c_hits" hit "$scratch/c-$target.trace"
    standalone_path=$(cached_piece "$scratch/c-$target.trace" libclang_rt.ubsan_standalone.a)
    echo "case 2 $target standalone: $(build_seconds "$scratch/c-$target.trace" libclang_rt.ubsan_standalone.a)s"

    extension=
    case $target in
    *windows*) extension=.exe ;;
    esac
    cxx_out=$out/ubsan-cxx-$target$extension
    TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
        "$tonic" c++ -target "$target" -O0 -g -fsanitize=undefined,vptr "$programs/ubsan.cpp" -o "$cxx_out" 2>"$scratch/cxx-$target.trace"
    expect_count "case 2 $target C++ builds" "$(count_builds_of "$scratch/cxx-$target.trace" $names)" 1 build "$scratch/cxx-$target.trace"
    expect_count "case 2 $target C++ hits" "$(count_hits_of "$scratch/cxx-$target.trace" $names)" 1 hit "$scratch/cxx-$target.trace"
    manifest_path=$(cached_piece "$scratch/cxx-$target.trace" libclang_rt.ubsan_standalone.a)
    cxx_path=$(cached_piece "$scratch/cxx-$target.trace" libclang_rt.ubsan_standalone_cxx.a)
    if [ "$manifest_path" != "$standalone_path" ]; then
        echo "cache-ubsan: $target C++ link used a different standalone archive" >&2
        exit 1
    fi
    echo "case 2 $target cxx: $(build_seconds "$scratch/cxx-$target.trace" libclang_rt.ubsan_standalone_cxx.a)s"
done
echo "case 2: all 8 targets C and C++ archives built"

# 3. A changed staged source rebuilds once; a moved install still hits.
printf '\n// cache-ubsan source change\n' >>"$install/lib/llvm/compiler-rt/lib/ubsan/ubsan_monitor.cpp"
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl -O0 -g -fsanitize=undefined "$programs/ubsan.c" -o "$out/ubsan3" 2>"$scratch/c3-change.trace"
expect_count "case 3 source edit builds" "$(count_builds_of "$scratch/c3-change.trace" $names)" 1 build "$scratch/c3-change.trace"
expect_count "case 3 source edit hits" "$(count_hits_of "$scratch/c3-change.trace" $names)" 0 hit "$scratch/c3-change.trace"
change_hash=$(digest "$out/ubsan3")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-musl -O0 -g -fsanitize=undefined "$programs/ubsan.c" -o "$out/ubsan3-moved" 2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds_of "$scratch/c3-moved.trace" $names)" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits_of "$scratch/c3-moved.trace" $names)" 1 hit "$scratch/c3-moved.trace"
if [ "$(digest "$out/ubsan3-moved")" != "$change_hash" ]; then
    echo "cache-ubsan: moved install changed the program bytes" >&2
    exit 1
fi
echo "case 3: source edit rebuilt once, moved install hit"

# 4. Four simultaneous links on a cold cache build each piece once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target x86_64-linux-musl -O0 -g -fsanitize=undefined "$programs/ubsan.c" \
            -o "$out/race$index" 2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
builds=0
hits=0
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-ubsan: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" $names)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" $names)))
done
if [ "$builds" -ne 1 ] || [ "$hits" -ne 3 ]; then
    echo "cache-ubsan: four race links had $builds builds and $hits hits, expected 1 and 3" >&2
    exit 1
fi
race_hash=$(digest "$out/race1")
for index in 2 3 4; do
    if [ "$(digest "$out/race$index")" != "$race_hash" ]; then
        echo "cache-ubsan: race link $index bytes differ" >&2
        exit 1
    fi
done
echo "case 4: four race links built once"

# 5. Non-linking commands succeed with an unusable cache root; an unwritable root fails naming the piece.
check_lazy_commands x86_64-linux-musl "$hello_source"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"
rm -f "$unwritable"
: >"$unwritable"
case5_out=$scratch/case5-out
rm -rf "$case5_out"
mkdir -p "$case5_out"
if TONIC_GLOBAL_CACHE_DIR=$unwritable "$tonic" cc -target aarch64-macos -O0 -fsanitize=undefined \
    "$programs/ubsan.c" -o "$case5_out/ubsan" >"$case5_out/stdout" 2>"$unwritable_stderr"; then
    echo "cache-ubsan: link with unwritable cache root succeeded" >&2
    exit 1
fi
for needed in ": failed to build lib" "$unwritable" TONIC_GLOBAL_CACHE_DIR aarch64-macos; do
    if ! grep -F -q "$needed" "$unwritable_stderr"; then
        echo "cache-ubsan: unwritable cache error missing '$needed':" >&2
        cat "$unwritable_stderr" >&2
        exit 1
    fi
done
echo "case 5: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 6. Other links and trap-only succeed alongside cached ubsan runtimes, and the existing suite passes.
case6_cache=$scratch/case6-cache
mkdir -p "$case6_cache"
out6=$scratch/out6
mkdir -p "$out6"
export TONIC_GLOBAL_CACHE_DIR=$case6_cache
cd "$out6"
"$tonic" cc -target x86_64-macos -O2 "$programs/hello.c" -o hello-macos
"$tonic" c++ -target x86_64-macos -O2 "$programs/cxx.cpp" -o cxx-macos
"$tonic" cc -target x86_64-macos -O0 -fsanitize=undefined -fsanitize-trap=undefined "$programs/ubsan.c" -o trap-macos
unset TONIC_GLOBAL_CACHE_DIR
cd "$scratch"
case6_suite_cache=$scratch/case6-suite-cache
case6_suite_out=$scratch/case6-suite-out
TONIC_GLOBAL_CACHE_DIR=$case6_suite_cache TONIC_UBSAN_TARGETS=aarch64-macos \
    sh "$repo/tests/ubsan.sh" "$tonic" "$case6_suite_out"
echo "case 6: macos links and trap-only succeeded; tests/ubsan.sh passed"

# 7. Shell syntax and optional cache and piece-runner suites.
sh -n "$here/cache-ubsan.sh" "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 7: bootstrap and stage-pieces syntax ok"
echo "cache-ubsan: PASS"
