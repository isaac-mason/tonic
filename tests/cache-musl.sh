#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
    echo "usage: $0 <tonic> <install lib dir>" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
. "$here/host.sh"

tonic_source=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
install_source=$(cd "$2" && pwd)
scratch=$(mktemp -d "${TMPDIR%/}/tonic-cache-musl.XXXXXX")
scratch=$(cd "$scratch" && pwd)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM

install=$scratch/install
mkdir -p "$install"
cp "$tonic_source" "$install/tonic"
cp -R "$install_source" "$install/lib"
tonic=$install/tonic
sh "$repo/tools/stage-pieces.sh" "$repo" "$install/lib"
reference=$scratch/reference-libc.a
cp "$install/lib/x86_64-linux-musl/libc.a" "$reference"
rm -f "$install/lib/x86_64-linux-musl/libc.a"
hello_source=$repo/tests/programs/hello.c
programs=$here/programs
llvm_bin=${TONIC_LLVM_BIN:-$repo/build/stage1/llvm/bin}

count_builds() {
    grep -c ' build ' "$1" 2>/dev/null || true
}

count_hits() {
    grep -c ' hit ' "$1" 2>/dev/null || true
}

expect_count() {
    if [ "$2" -ne "$3" ]; then
        echo "cache-musl: $1: expected $3 lines of '$4', got $2" >&2
        cat "$5" >&2
        exit 1
    fi
}

cache_archive() {
    found=$(find "$1/o" -type f -name libc.a 2>/dev/null)
    if [ -z "$found" ]; then
        echo "cache-musl: no cached libc.a under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-musl: multiple cached libc.a files under $1/o: $found" >&2
        exit 1
    fi
    printf '%s\n' "$found"
}

out=$scratch/out
mkdir -p "$out"

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
hello=$out/hello
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds "$scratch/first.trace")" 1 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits "$scratch/first.trace")" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds "$scratch/second.trace")" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits "$scratch/second.trace")" 1 hit "$scratch/second.trace"
if [ "$(digest "$hello")" != "$first_hash" ]; then
    echo "cache-musl: warm link changed the program bytes" >&2
    exit 1
fi
archive1=$(cache_archive "$cache1")
echo "case 1: cold build 1, warm hit 0 builds, identical program bytes"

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
expect_count "case 2 first link builds" "$(count_builds "$scratch/c2-first.trace")" 1 build "$scratch/c2-first.trace"
archive2=$(cache_archive "$cache2")
rm -f "$hello2"
TONIC_GLOBAL_CACHE_DIR=$cache2 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello2" 2>"$scratch/c2-relink.trace"
expect_count "case 2 relink builds" "$(count_builds "$scratch/c2-relink.trace")" 0 build "$scratch/c2-relink.trace"
expect_count "case 2 relink hits" "$(count_hits "$scratch/c2-relink.trace")" 1 hit "$scratch/c2-relink.trace"
if [ "$(cache_archive "$cache2")" != "$archive2" ]; then
    echo "cache-musl: relink changed the cached libc.a path" >&2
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
    builds=$((builds + $(count_builds "$scratch/race$index.trace")))
    hits=$((hits + $(count_hits "$scratch/race$index.trace")))
done
if [ "$builds" -ne 1 ] || [ "$hits" -ne 3 ]; then
    echo "cache-musl: four race links had $builds builds and $hits hits, expected 1 and 3" >&2
    exit 1
fi
archive2r=$(cache_archive "$cache2r")
echo "case 2: relink hit, four race links built $archive2r once"

# 3. Compare members, symbols and .text with build_pieces output.
python3 - "$archive1" "$reference" "$llvm_bin" "$tonic" "$scratch" <<'PY'
import os
import shutil
import subprocess
import sys

archive, reference, llvm_bin, tonic, scratch = sys.argv[1:6]

def tool(name, fallback):
    path = os.path.join(llvm_bin, name)
    return [path] if os.path.exists(path) else fallback

ar = tool("llvm-ar", [tonic, "ar"])
nm = tool("llvm-nm", ["nm"])
objcopy = tool("llvm-objcopy", [tonic, "objcopy"])

def run(command, **kwargs):
    proc = subprocess.run(command, capture_output=True, text=True, **kwargs)
    if proc.returncode != 0:
        raise AssertionError("%s failed (%d): %s" % (" ".join(command), proc.returncode, proc.stderr))
    return proc

def members(path):
    proc = run(ar + ["t", path])
    return [line.strip() for line in proc.stdout.splitlines()
            if line.strip() and not line.strip().startswith("__.SYMDEF")]

new_members = members(archive)
ref_members = members(reference)
if new_members != ref_members:
    for index, (a, b) in enumerate(zip(new_members, ref_members)):
        if a != b:
            raise AssertionError("ar t member %d differs: cache %s, reference %s" % (index, a, b))
    raise AssertionError("ar t member count differs: cache %d, reference %d" % (len(new_members), len(ref_members)))

new_dir = os.path.join(scratch, "compare-new")
ref_dir = os.path.join(scratch, "compare-ref")
os.makedirs(new_dir)
os.makedirs(ref_dir)
run(ar + ["x", archive], cwd=new_dir)
run(ar + ["x", reference], cwd=ref_dir)
text_new = os.path.join(scratch, "compare-new.text")
text_ref = os.path.join(scratch, "compare-ref.text")
for member in new_members:
    a = os.path.join(ref_dir, member)
    b = os.path.join(new_dir, member)
    ref_symbols = run(nm + ["-g", a]).stdout
    new_symbols = run(nm + ["-g", b]).stdout
    if ref_symbols != new_symbols:
        raise AssertionError("nm -g differs for member %s" % member)
    run(objcopy + ["-O", "binary", "--only-section=.text", a, text_ref])
    run(objcopy + ["-O", "binary", "--only-section=.text", b, text_new])
    with open(text_ref, "rb") as handle:
        ref_text = handle.read()
    with open(text_new, "rb") as handle:
        new_text = handle.read()
    if ref_text != new_text:
        raise AssertionError(".text differs for member %s" % member)
print("case 3: %d members equal in ar t, nm -g and .text" % len(new_members))
PY

# 4. A changed staged header rebuilds once; a moved install still hits.
cache4=$scratch/cache4
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4" 2>"$scratch/c4-first.trace"
expect_count "case 4 first link builds" "$(count_builds "$scratch/c4-first.trace")" 1 build "$scratch/c4-first.trace"
printf '\n/* cache-musl header change */\n' >>"$install/lib/libc/musl/include/stdio.h"
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4" 2>"$scratch/c4-header.trace"
expect_count "case 4 header rebuild builds" "$(count_builds "$scratch/c4-header.trace")" 1 build "$scratch/c4-header.trace"
expect_count "case 4 header rebuild hits" "$(count_hits "$scratch/c4-header.trace")" 0 hit "$scratch/c4-header.trace"
header_hash=$(digest "$out/hello4")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4-moved" 2>"$scratch/c4-moved.trace"
expect_count "case 4 moved link builds" "$(count_builds "$scratch/c4-moved.trace")" 0 build "$scratch/c4-moved.trace"
expect_count "case 4 moved link hits" "$(count_hits "$scratch/c4-moved.trace")" 1 hit "$scratch/c4-moved.trace"
if [ "$(digest "$out/hello4-moved")" != "$header_hash" ]; then
    echo "cache-musl: moved install changed the program bytes" >&2
    exit 1
fi
echo "case 4: header edit rebuilt once, moved install hit"

# 5. Commands that never link with libc succeed with an unusable cache root.
bad=/nonexistent/x
if [ -e "$bad" ]; then
    echo "cache-musl: $bad unexpectedly exists" >&2
    exit 1
fi
out5=$scratch/out5
mkdir -p "$out5"
TONIC_GLOBAL_CACHE_DIR=$bad "$tonic" --version >/dev/null
TONIC_GLOBAL_CACHE_DIR=$bad "$tonic" cc -target x86_64-linux-musl -### "$hello_source" >/dev/null 2>"$out5/hash.txt"
TONIC_GLOBAL_CACHE_DIR=$bad "$tonic" cc -target x86_64-linux-musl -E "$hello_source" -o "$out5/hello.i"
TONIC_GLOBAL_CACHE_DIR=$bad "$tonic" cc -target x86_64-linux-musl -S "$hello_source" -o "$out5/hello.s"
TONIC_GLOBAL_CACHE_DIR=$bad "$tonic" cc -target x86_64-linux-musl -c "$hello_source" -o "$out5/hello.o"
TONIC_GLOBAL_CACHE_DIR=$bad "$tonic" cc -target x86_64-linux-musl -r "$out5/hello.o" -o "$out5/hello.r"
if [ -e "$bad" ]; then
    echo "cache-musl: cache path $bad was created" >&2
    exit 1
fi
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# 6. An unwritable cache root fails a real link with a full diagnostic.
unwritable=$scratch/unwritable-cache
: >"$unwritable"
out6=$scratch/out6
mkdir -p "$out6"
if TONIC_GLOBAL_CACHE_DIR=$unwritable "$tonic" cc -target x86_64-linux-musl "$hello_source" \
    -o "$out6/hello" >"$out6/stdout" 2>"$out6/stderr"; then
    echo "cache-musl: link with unwritable cache root succeeded" >&2
    exit 1
fi
for needed in libc.a "$unwritable" TONIC_GLOBAL_CACHE_DIR x86_64-linux-musl; do
    if ! grep -F -q "$needed" "$out6/stderr"; then
        echo "cache-musl: unwritable cache error missing '$needed':" >&2
        cat "$out6/stderr" >&2
        exit 1
    fi
done
echo "case 6: unwritable cache diagnostic: $(cat "$out6/stderr")"

# 7. Other musl links keep using shipped pieces without opening the cache.
case7_cache=$scratch/case7-cache
: >"$case7_cache"
out7=$scratch/out7
mkdir -p "$out7"
export TONIC_GLOBAL_CACHE_DIR=$case7_cache
cd "$out7"
"$tonic" cc -target aarch64-linux-musl -O2 "$programs/hello.c" -o hello-aarch64
"$tonic" cc -target aarch64-linux-musl -O2 "$programs/threads.c" -o threads-aarch64
"$tonic" c++ -target aarch64-linux-musl -O2 "$programs/cxx.cpp" -o cxx-aarch64
"$tonic" cc -target aarch64-linux-musl -O2 -g "$programs/hello.c" -o hello-debug-aarch64
"$tonic" cc -target aarch64-linux-musl -O2 -fPIC -shared "$programs/library.c" -o library-aarch64.so
"$tonic" cc -target aarch64-linux-musl -O2 -dynamic "$programs/use_library.c" library-aarch64.so -o use-library-aarch64
"$tonic" cc -target aarch64-linux-musl -O2 -fPIE -pie "$programs/hello.c" -o pie-aarch64
"$tonic" cc -target x86_64-linux-musl -O2 -fPIE -pie "$programs/hello.c" -o pie-x86_64
"$tonic" cc -target x86_64-linux-musl -O2 -fPIC -shared "$programs/library.c" -o library-x86_64.so
"$tonic" cc -target x86_64-linux-musl -O2 -dynamic "$programs/use_library.c" library-x86_64.so -o use-library-x86_64
unset TONIC_GLOBAL_CACHE_DIR
cd "$scratch"
if [ "$(wc -c <"$case7_cache" | tr -d ' ')" -ne 0 ]; then
    echo "cache-musl: shipped-piece links wrote to the cache path" >&2
    exit 1
fi
echo "case 7: aarch64 musl, static PIE and shared musl links used shipped pieces"

# 8. Shell syntax and optional cache and piece-runner suites.
sh -n "$repo/bootstrap" "$repo/tools/stage-pieces.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: bootstrap and stage-pieces syntax ok"
echo "cache-musl: PASS"
