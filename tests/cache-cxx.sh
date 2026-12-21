#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"
cxx_pieces="libc++.a libc++abi.a"
host_target=$host_arch-macos
reference=$scratch/reference
mkdir -p "$reference"
for target in $targets; do
    mkdir -p "$reference/$target"
    for lib in libc++.a libc++abi.a; do
        cp "$install/lib/$target/$lib" "$reference/$target/$lib"
        rm -f "$install/lib/$target/$lib"
    done
done
expected="cxx shapes=7 a=3 caught=3 sum=1998"

build_dirs() {
    sed -n 's/^[0-9a-f][0-9a-f]* build \(.*\) [0-9][0-9]*\.[0-9]*$/\1/p' "$1"
}

no_cxx_outputs() {
    if [ ! -d "$1/o" ]; then
        return 0
    fi
    found=$(find "$1/o" \( -name libc++.a -o -name libc++abi.a \) -print 2>/dev/null | head -n 1)
    if [ -n "$found" ]; then
        echo "cache-cxx: unexpected C++ archive in $1: $found" >&2
        exit 1
    fi
}

# 1. Cold build, then a warm hit with identical bytes, then run natively.
cache1=$scratch/cache1
hello=$out/hello
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" c++ -target "$host_target" -O2 "$programs/cxx.cpp" -o "$hello" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" $cxx_pieces)" 2 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" $cxx_pieces)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
build_dirs "$scratch/first.trace" >"$scratch/first.dirs"
abi_dir=
cxx_dir=
while IFS= read -r dir; do
    if [ -f "$dir/libc++abi.a" ]; then
        abi_dir=$dir
    fi
    if [ -f "$dir/libc++.a" ]; then
        cxx_dir=$dir
    fi
done <"$scratch/first.dirs"
if [ -z "$abi_dir" ] || [ -z "$cxx_dir" ]; then
    echo "cache-cxx: missing cached archives in $scratch/first.trace" >&2
    cat "$scratch/first.trace" >&2
    exit 1
fi
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" c++ -target "$host_target" -O2 "$programs/cxx.cpp" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" $cxx_pieces)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" $cxx_pieces)" 2 hit "$scratch/second.trace"
if [ "$(digest "$hello")" != "$first_hash" ]; then
    echo "cache-cxx: warm link changed the program bytes" >&2
    exit 1
fi
actual=$("$hello")
if [ "$actual" != "$expected" ]; then
    echo "cache-cxx: native $host_target printed '$actual', expected '$expected'" >&2
    exit 1
fi
echo "case 1: cold build 2, warm hit 0 builds, identical bytes, native output ok"

# 2. Every request on every target links, and matches build_pieces output.
cache2=$scratch/cache2
pairs=$scratch/case2-pairs
: >"$pairs"
for target in $targets; do
    extension=
    case $target in
    *windows*) extension=.exe ;;
    esac
    TONIC_GLOBAL_CACHE_DIR=$cache2 TONIC_CACHE_TRACE=1 \
        "$tonic" c++ -target "$target" -O2 "$programs/cxx.cpp" -o "$out/cxx-$target$extension" \
        2>"$scratch/link-$target.trace"
    expect_count "case 2 $target hits" "$(count_hits_of "$scratch/link-$target.trace" $cxx_pieces)" 0 hit "$scratch/link-$target.trace"
    build_dirs "$scratch/link-$target.trace" >"$scratch/link-$target.dirs"
    abi_dir=
    cxx_dir=
    while IFS= read -r dir; do
        if [ -f "$dir/libc++abi.a" ]; then
            abi_dir=$dir
        fi
        if [ -f "$dir/libc++.a" ]; then
            cxx_dir=$dir
        fi
    done <"$scratch/link-$target.dirs"
    if [ -z "$abi_dir" ] || [ -z "$cxx_dir" ]; then
        echo "cache-cxx: missing cold build of $target archives" >&2
        cat "$scratch/link-$target.trace" >&2
        exit 1
    fi
    printf '%s %s %s %s\n' "$target" libc++abi.a "$abi_dir/libc++abi.a" "$reference/$target/libc++abi.a" >>"$pairs"
    printf '%s %s %s %s\n' "$target" libc++.a "$cxx_dir/libc++.a" "$reference/$target/libc++.a" >>"$pairs"
done
for target in x86_64-linux-gnu.2.17 aarch64-linux-gnu.2.18; do
    TONIC_GLOBAL_CACHE_DIR=$cache2 TONIC_CACHE_TRACE=1 \
        "$tonic" c++ -target "$target" -O2 "$programs/cxx.cpp" -o "$out/cxx-$target" 2>"$scratch/link-$target.trace"
    if [ "$(count_hits_of "$scratch/link-$target.trace" $cxx_pieces)" -lt 2 ]; then
        echo "cache-cxx: $target did not hit cached libc++ and libc++abi" >&2
        cat "$scratch/link-$target.trace" >&2
        exit 1
    fi
done
python3 - "$pairs" "$llvm_bin" "$tonic" "$scratch" <<'PY'
import os
import subprocess
import sys

pairs_path, llvm_bin, tonic, scratch = sys.argv[1:5]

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

total_members = 0
for line in open(pairs_path):
    if not line.strip():
        continue
    target, lib, archive, reference = line.split()
    new_members = members(archive)
    ref_members = members(reference)
    if new_members != ref_members:
        for index, (a, b) in enumerate(zip(new_members, ref_members)):
            if a != b:
                raise AssertionError("%s %s ar t member %d differs: cache %s, reference %s" % (target, lib, index, a, b))
        raise AssertionError("%s %s ar t member count differs: cache %d, reference %d" % (target, lib, len(new_members), len(ref_members)))
    new_dir = os.path.join(scratch, "compare-new", target, lib)
    ref_dir = os.path.join(scratch, "compare-ref", target, lib)
    os.makedirs(new_dir, exist_ok=True)
    os.makedirs(ref_dir, exist_ok=True)
    run(ar + ["x", archive], cwd=new_dir)
    run(ar + ["x", reference], cwd=ref_dir)
    text_new = os.path.join(scratch, "compare-new.text")
    text_ref = os.path.join(scratch, "compare-ref.text")
    for member in new_members:
        a = os.path.join(ref_dir, member)
        b = os.path.join(new_dir, member)
        if run(nm + ["-g", a]).stdout != run(nm + ["-g", b]).stdout:
            raise AssertionError("%s %s nm -g differs for member %s" % (target, lib, member))
        strip = ["--strip-all"] if "windows" in target else []
        run(objcopy + ["-O", "binary", "--only-section=.text"] + strip + [a, text_ref])
        run(objcopy + ["-O", "binary", "--only-section=.text"] + strip + [b, text_new])
        with open(text_ref, "rb") as handle:
            ref_text = handle.read()
        with open(text_new, "rb") as handle:
            new_text = handle.read()
        if ref_text != new_text:
            raise AssertionError("%s %s .text differs for member %s" % (target, lib, member))
    total_members += len(new_members)
print("case 2 oracle: %d archives, %d members equal in ar t, nm -g and .text" % (16, total_members))
PY
if command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1; then
    docker_output=$(docker run --rm --platform linux/amd64 -v "$scratch:$scratch" alpine:3.20 "$out/cxx-x86_64-linux-musl")
    if [ "$docker_output" != "$expected" ]; then
        echo "cache-cxx: docker linux/amd64 printed '$docker_output', expected '$expected'" >&2
        exit 1
    fi
    echo "case 2 docker linux/amd64: $docker_output"
else
    echo "case 2 docker linux/amd64: skipped (Docker not running)"
fi

# A C link builds neither piece; an ABI-only request builds only libc++abi.a.
cache_c=$scratch/cache-c
TONIC_GLOBAL_CACHE_DIR=$cache_c TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-macos "$hello_source" -o "$out/hello-c" 2>"$scratch/c-link.trace"
no_cxx_outputs "$cache_c"
cache_abi=$scratch/cache-abi
TONIC_GLOBAL_CACHE_DIR=$cache_abi TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target "$host_target" -fsanitize=undefined "$hello_source" -o "$out/ubsan-hello" 2>"$scratch/abi-only.trace"
expect_count "case 2 ABI-only builds" "$(count_builds_of "$scratch/abi-only.trace" $cxx_pieces)" 1 build "$scratch/abi-only.trace"
abi_only=$(find "$cache_abi/o" -type f -name libc++abi.a 2>/dev/null)
if [ -z "$abi_only" ]; then
    echo "cache-cxx: ABI-only request did not build libc++abi.a" >&2
    exit 1
fi
if [ -n "$(find "$cache_abi/o" -type f -name libc++.a 2>/dev/null)" ]; then
    echo "cache-cxx: ABI-only request built libc++.a" >&2
    exit 1
fi
echo "case 2: C link built neither piece; ABI-only request built only libc++abi.a"

# 3. A changed staged source rebuilds one piece; a moved install still hits.
cache3=$scratch/cache3
hello3=$out/hello3
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" c++ -target "$host_target" -O2 "$programs/cxx.cpp" -o "$hello3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" $cxx_pieces)" 2 build "$scratch/c3-first.trace"
printf '\n// cache-cxx source change\n' >>"$install/lib/llvm/libcxxabi/src/abort_message.cpp"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" c++ -target "$host_target" -O2 "$programs/cxx.cpp" -o "$hello3" 2>"$scratch/c3-source.trace"
expect_count "case 3 source change builds" "$(count_builds_of "$scratch/c3-source.trace" $cxx_pieces)" 1 build "$scratch/c3-source.trace"
expect_count "case 3 source change hits" "$(count_hits_of "$scratch/c3-source.trace" $cxx_pieces)" 1 hit "$scratch/c3-source.trace"
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" c++ -target "$host_target" -O2 "$programs/cxx.cpp" -o "$out/hello3-moved" 2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds_of "$scratch/c3-moved.trace" $cxx_pieces)" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits_of "$scratch/c3-moved.trace" $cxx_pieces)" 2 hit "$scratch/c3-moved.trace"
actual=$("$out/hello3-moved")
if [ "$actual" != "$expected" ]; then
    echo "cache-cxx: moved $host_target printed '$actual', expected '$expected'" >&2
    exit 1
fi
echo "case 3: source edit rebuilt libc++abi.a once, moved install hit"

# 4. Four simultaneous links on a cold cache build each piece once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" c++ -target "$host_target" -O2 "$programs/cxx.cpp" -o "$out/race$index" \
            2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
for index in 1 2 3 4; do
    race_status=$(cat "$scratch/race$index.status")
    if [ "$race_status" -ne 0 ]; then
        echo "cache-cxx: race link $index exited $race_status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    actual=$("$out/race$index")
    if [ "$actual" != "$expected" ]; then
        echo "cache-cxx: race link $index printed '$actual', expected '$expected'" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" $cxx_pieces)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" $cxx_pieces)))
done
if [ "$builds" -ne 2 ] || [ "$hits" -ne 6 ]; then
    echo "cache-cxx: four race links had $builds builds and $hits hits, expected 2 and 6" >&2
    exit 1
fi
echo "case 4: four race links built 2 pieces once and hit 6 times"

# 5. Commands that never link with C++ succeed with an unusable cache root.
check_lazy_commands x86_64-linux-musl "$hello_source"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# An unwritable cache root fails a real C++ link with a full diagnostic.
rm -f "$unwritable"
: >"$unwritable"
rm -rf "$scratch/unwritable-out"
mkdir -p "$scratch/unwritable-out"
if TONIC_GLOBAL_CACHE_DIR=$unwritable "$tonic" c++ -target "$host_target" "$programs/cxx.cpp" \
    -o "$scratch/unwritable-out/hello" >"$scratch/unwritable-out/stdout" 2>"$unwritable_stderr"; then
    echo "cache-cxx: link with unwritable cache root succeeded" >&2
    exit 1
fi
for needed in ": failed to build lib" "$unwritable" TONIC_GLOBAL_CACHE_DIR "$host_target"; do
    if ! grep -F -q "$needed" "$unwritable_stderr"; then
        echo "cache-cxx: unwritable cache error missing '$needed':" >&2
        cat "$unwritable_stderr" >&2
        exit 1
    fi
done
echo "case 5: unwritable cache diagnostic names libc++abi.a and the variable"

# 6. Other families' requests still succeed alongside the cached C++ pieces.
shipped_cache=$scratch/shipped-cache
TONIC_GLOBAL_CACHE_DIR=$shipped_cache \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$out/hello-glibc-shipped"
TONIC_GLOBAL_CACHE_DIR=$shipped_cache \
    "$tonic" cc -target x86_64-macos "$hello_source" -o "$out/hello-macos-shipped"
TONIC_GLOBAL_CACHE_DIR=$shipped_cache \
    "$tonic" cc -target aarch64-linux-musl "$hello_source" -o "$out/hello-musl-shipped"
echo "case 6: glibc, macos and aarch64 musl C links succeeded"

# 7. Shell syntax and optional cache and piece-runner suites.
sh -n "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh" "$here/cache-cxx.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 7: bootstrap, stage-pieces and cache-cxx syntax ok"
echo "cache-cxx: PASS"
