#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

abilists=$install/lib/libc/glibc/abilists
cp "$abilists" "$scratch/abilists.original"

cache_stubs_dir() {
    found=$(find "$1/o" -type f -name libc.so.6 2>/dev/null)
    if [ -z "$found" ]; then
        echo "cache-glibc-stubs: no cached libc.so.6 under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-glibc-stubs: multiple cached libc.so.6 files under $1/o: $found" >&2
        exit 1
    fi
    dirname "$found"
}

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
hello=$out/hello
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$hello" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" libc.so.6)" 1 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" libc.so.6)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" libc.so.6)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" libc.so.6)" 1 hit "$scratch/second.trace"
if [ "$(digest "$hello")" != "$first_hash" ]; then
    echo "cache-glibc-stubs: warm link changed the program bytes" >&2
    exit 1
fi
stubs1=$(cache_stubs_dir "$cache1")
if [ "$(basename "$(dirname "$stubs1")")" != o ]; then
    echo "cache-glibc-stubs: cached stubs not under o/<digest>/: $stubs1" >&2
    exit 1
fi
count1=$(find "$stubs1" -type f | wc -l | tr -d ' ')
if [ "$count1" -ne 8 ]; then
    echo "cache-glibc-stubs: expected 8 stub libraries, found $count1 in $stubs1" >&2
    ls -la "$stubs1" >&2
    exit 1
fi
for name in libc.so.6 libld.so.2 libm.so.6 libresolv.so.2 libpthread.so.0 libdl.so.2 librt.so.1 libutil.so.1; do
    if [ ! -f "$stubs1/$name" ]; then
        echo "cache-glibc-stubs: missing $name in $stubs1" >&2
        exit 1
    fi
done
echo "case 1: cold build 1, warm hit 0 builds, identical program bytes"

# 2. Every target and glibc version links.
python3 - "$tonic" "$hello_source" "$scratch" <<'PY'
import os
import subprocess
import sys

tonic, hello, scratch = sys.argv[1:4]

targets = [
    "x86_64-linux-gnu.2.28", "x86_64-linux-gnu",
    "x86_64-linux-gnu.2.33", "x86_64-linux-gnu.2.34", "x86_64-linux-gnu.2.38",
    "aarch64-linux-gnu.2.28", "aarch64-linux-gnu",
    "aarch64-linux-gnu.2.33", "aarch64-linux-gnu.2.34", "aarch64-linux-gnu.2.38",
]

for target in targets:
    cache = os.path.join(scratch, "matrix-" + target)
    env = dict(os.environ, TONIC_GLOBAL_CACHE_DIR=cache, TONIC_CACHE_TRACE="1")
    output = os.path.join(scratch, "hello-" + target)
    proc = subprocess.run([tonic, "cc", "-target", target, hello, "-o", output],
                          capture_output=True, text=True, env=env)
    if proc.returncode != 0:
        raise AssertionError("link failed for %s: %s" % (target, proc.stderr))
    trace = proc.stderr.splitlines()
    builds = []
    hits = []
    for line in trace:
        words = line.split()
        if len(words) < 3:
            continue
        if words[1] == "build" and os.path.isfile(os.path.join(words[2], "libc.so.6")):
            builds.append(line)
        if words[1] == "hit" and os.path.isfile(os.path.join(words[2], "libc.so.6")):
            hits.append(line)
    if len(builds) != 1 or hits:
        raise AssertionError("trace for %s: expected 1 build and 0 hits: %s" % (target, proc.stderr))
    directories = []
    for root, _, names in os.walk(os.path.join(cache, "o")):
        if "libc.so.6" in names:
            directories.append(root)
    if len(directories) != 1:
        raise AssertionError("expected one stub output directory for %s, got %r" % (target, directories))
print("case 2: %d target/version links built the stub library" % len(targets))
PY

# 3. An abilists edit rebuilds the entry once; a moved install still hits.
cache3=$scratch/cache3
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu.2.34 "$hello_source" -o "$out/hello3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" libc.so.6)" 1 build "$scratch/c3-first.trace"
first3_hash=$(digest "$out/hello3")
printf '\ncache-glibc-stubs abilists change\n' >>"$abilists"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu.2.34 "$hello_source" -o "$out/hello3" 2>"$scratch/c3-abilists.trace"
expect_count "case 3 abilists rebuild builds" "$(count_builds_of "$scratch/c3-abilists.trace" libc.so.6)" 1 build "$scratch/c3-abilists.trace"
expect_count "case 3 abilists rebuild hits" "$(count_hits_of "$scratch/c3-abilists.trace" libc.so.6)" 0 hit "$scratch/c3-abilists.trace"
if [ "$(digest "$out/hello3")" != "$first3_hash" ]; then
    echo "cache-glibc-stubs: abilists edit changed the program bytes" >&2
    exit 1
fi
entries=$(find "$cache3/o" -type f -name libc.so.6 | wc -l | tr -d ' ')
if [ "$entries" -ne 2 ]; then
    echo "cache-glibc-stubs: expected 2 stub cache entries after one abilists edit, got $entries" >&2
    exit 1
fi
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-gnu.2.34 "$hello_source" -o "$out/hello3-moved" 2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds_of "$scratch/c3-moved.trace" libc.so.6)" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits_of "$scratch/c3-moved.trace" libc.so.6)" 1 hit "$scratch/c3-moved.trace"
if [ "$(digest "$out/hello3-moved")" != "$first3_hash" ]; then
    echo "cache-glibc-stubs: moved install changed the program bytes" >&2
    exit 1
fi
cp "$scratch/abilists.original" "$abilists"
echo "case 3: abilists edit rebuilt once, moved install hit"

# 4. Four simultaneous cold links build once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$out/race$index" \
            2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-glibc-stubs: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    if [ "$(digest "$out/race$index")" != "$first_hash" ]; then
        echo "cache-glibc-stubs: race link $index bytes differ" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" libc.so.6)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" libc.so.6)))
done
if [ "$builds" -ne 1 ] || [ "$hits" -ne 3 ]; then
    echo "cache-glibc-stubs: four race links had $builds builds and $hits hits, expected 1 and 3" >&2
    exit 1
fi
echo "case 4: four race links built $(cache_stubs_dir "$cache4") once"

# 5. Commands that never link succeed with an unusable cache root.
check_lazy_commands x86_64-linux-gnu "$hello_source"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# 6. An unwritable cache root fails a real link with a full diagnostic.
check_unwritable_cache ": failed to build lib" x86_64-linux-gnu "$hello_source"
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 7. Other families' links still succeed alongside the cached glibc stubs.
case7_cache=$scratch/case7-cache
mkdir -p "$case7_cache"
out7=$scratch/out7
mkdir -p "$out7"
export TONIC_GLOBAL_CACHE_DIR=$case7_cache
cd "$out7"
"$tonic" cc -target aarch64-windows-gnu -O2 "$programs/hello.c" -o hello-aarch64.exe
"$tonic" cc -target x86_64-macos -O2 "$programs/hello.c" -o hello-x86_64-macos
unset TONIC_GLOBAL_CACHE_DIR
cd "$scratch"
echo "case 7: windows and macos links succeeded"

# 8. Shell syntax and optional cache and piece-runner suites.
sh -n "$here/cache-glibc-stubs.sh" "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: test and stage-pieces syntax ok"
echo "cache-glibc-stubs: PASS"
