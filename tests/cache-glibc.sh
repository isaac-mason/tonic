#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

glibc_pieces=""
for arch in x86_64 aarch64; do
    for minor in 32 33 34; do
        for piece in crt1.o Scrt1.o libc_nonshared.a; do
            glibc_pieces="$glibc_pieces glibc-2.$minor/$piece"
        done
    done
done

for arch in x86_64 aarch64; do
    for minor in 32 33 34; do
        variant="glibc-2.$minor"
        mkdir -p "$scratch/reference/$arch-linux-gnu/$variant"
        for piece in crt1.o Scrt1.o libc_nonshared.a; do
            cp "$install/lib/$arch-linux-gnu/$variant/$piece" \
                "$scratch/reference/$arch-linux-gnu/$variant/$piece"
            rm -f "$install/lib/$arch-linux-gnu/$variant/$piece"
        done
    done
done

cached_piece() {
    found=$(find "$1/o" -type f -path "*/$2/$3" 2>/dev/null || true)
    if [ -z "$found" ]; then
        echo "cache-glibc: no cached $2/$3 under $1/o" >&2
        exit 1
    fi
    count=$(printf '%s\n' "$found" | wc -l | tr -d ' ')
    if [ "$count" -ne 1 ]; then
        echo "cache-glibc: multiple cached $2/$3 files under $1/o: $found" >&2
        exit 1
    fi
    printf '%s\n' "$found"
}

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
hello=$out/hello
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$hello" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" $glibc_pieces)" 2 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" $glibc_pieces)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" $glibc_pieces)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" $glibc_pieces)" 2 hit "$scratch/second.trace"
if [ "$(digest "$hello")" != "$first_hash" ]; then
    echo "cache-glibc: warm link changed the program bytes" >&2
    exit 1
fi
cached_piece "$cache1" glibc-2.32 crt1.o >/dev/null
cached_piece "$cache1" glibc-2.32 libc_nonshared.a >/dev/null
echo "case 1: cold build 2, warm hit 0 builds, identical program bytes"

if command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1; then
    docker_output=$(docker run --rm --platform linux/amd64 -v "$scratch:$scratch" ubuntu:24.04 "$hello")
    if [ "$docker_output" != "hello" ]; then
        echo "cache-glibc: docker linux/amd64 printed '$docker_output', expected hello" >&2
        exit 1
    fi
    echo "case 1 docker linux/amd64: hello"
else
    echo "case 1 docker linux/amd64: skipped (Docker not running)"
fi

# 2. Every request and target links; compare each cached output with build_pieces.
pairs=$scratch/oracle-pairs.txt
: >"$pairs"
for arch in x86_64 aarch64; do
    for minor in 32 33 34; do
        target="$arch-linux-gnu.2.$minor"
        variant="glibc-2.$minor"
        cache="$scratch/case2/$arch-$minor"
        TONIC_GLOBAL_CACHE_DIR=$cache TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target "$target" "$hello_source" -o "$out/hello-$target" \
            2>"$scratch/c2-$target-static.trace"
        expect_count "case 2 $target static builds" "$(count_builds_of "$scratch/c2-$target-static.trace" $glibc_pieces)" 2 build \
            "$scratch/c2-$target-static.trace"
        expect_count "case 2 $target static hits" "$(count_hits_of "$scratch/c2-$target-static.trace" $glibc_pieces)" 0 hit \
            "$scratch/c2-$target-static.trace"
        TONIC_GLOBAL_CACHE_DIR=$cache TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target "$target" -fPIE -pie "$hello_source" -o "$out/pie-$target" \
            2>"$scratch/c2-$target-pie.trace"
        expect_count "case 2 $target pie builds" "$(count_builds_of "$scratch/c2-$target-pie.trace" $glibc_pieces)" 1 build \
            "$scratch/c2-$target-pie.trace"
        expect_count "case 2 $target pie hits" "$(count_hits_of "$scratch/c2-$target-pie.trace" $glibc_pieces)" 1 hit \
            "$scratch/c2-$target-pie.trace"
        for piece in crt1.o Scrt1.o libc_nonshared.a; do
            cached=$(cached_piece "$cache" "$variant" "$piece")
            printf '%s\t%s\n' "$scratch/reference/$arch-linux-gnu/$variant/$piece" "$cached" >>"$pairs"
        done
    done
done

python3 - "$pairs" "$scratch" "$llvm_bin" "$tonic" <<'PY'
import os
import shutil
import subprocess
import sys
import tempfile

pairs_path, scratch, llvm_bin, tonic = sys.argv[1:5]

def tool(name, fallback):
    path = os.path.join(llvm_bin, name)
    return [path] if os.path.exists(path) else fallback

ar = tool("llvm-ar", [tonic, "ar"])
nm = tool("llvm-nm", ["nm"])
objcopy = tool("llvm-objcopy", [tonic, "objcopy"])
objdump = tool("llvm-objdump", ["llvm-objdump"])

def run(command, **kwargs):
    proc = subprocess.run(command, capture_output=True, text=True, **kwargs)
    if proc.returncode != 0:
        raise AssertionError("%s failed (%d): %s" % (" ".join(command), proc.returncode, proc.stderr))
    return proc

def members(path):
    proc = run(ar + ["t", path])
    return [line.strip() for line in proc.stdout.splitlines()
            if line.strip() and not line.strip().startswith("__.SYMDEF")]

def compare_object(reference, cached, label):
    ref_symbols = run(nm + [reference]).stdout
    new_symbols = run(nm + [cached]).stdout
    if ref_symbols != new_symbols:
        raise AssertionError("nm differs for %s" % label)
    text_ref = os.path.join(scratch, "oracle-ref.text")
    text_new = os.path.join(scratch, "oracle-new.text")
    run(objcopy + ["-O", "binary", "--only-section=.text", reference, text_ref])
    run(objcopy + ["-O", "binary", "--only-section=.text", cached, text_new])
    with open(text_ref, "rb") as handle:
        ref_text = handle.read()
    with open(text_new, "rb") as handle:
        new_text = handle.read()
    if ref_text != new_text:
        raise AssertionError(".text differs for %s" % label)
    ref_relocations = run(objdump + ["-r", os.path.basename(reference)], cwd=os.path.dirname(reference)).stdout
    new_relocations = run(objdump + ["-r", os.path.basename(cached)], cwd=os.path.dirname(cached)).stdout
    if ref_relocations != new_relocations:
        raise AssertionError("relocations differ for %s" % label)

archive_members = 0
objects = 0
with open(pairs_path, "r", encoding="utf-8") as handle:
    for line in handle:
        reference, cached = line.rstrip("\n").split("\t")
        if reference.endswith(".a"):
            new_members = members(cached)
            ref_members = members(reference)
            if new_members != ref_members:
                raise AssertionError("ar t differs for %s: %r vs %r" % (reference, new_members, ref_members))
            ref_dir = tempfile.mkdtemp(dir=scratch, prefix="oracle-ref-")
            new_dir = tempfile.mkdtemp(dir=scratch, prefix="oracle-new-")
            run(ar + ["x", reference], cwd=ref_dir)
            run(ar + ["x", cached], cwd=new_dir)
            for member in ref_members:
                a = os.path.join(ref_dir, member)
                b = os.path.join(new_dir, member)
                ref_symbols = run(nm + ["-g", a]).stdout
                new_symbols = run(nm + ["-g", b]).stdout
                if ref_symbols != new_symbols:
                    raise AssertionError("nm -g differs for member %s of %s" % (member, reference))
                text_ref = os.path.join(scratch, "oracle-ref.text")
                text_new = os.path.join(scratch, "oracle-new.text")
                run(objcopy + ["-O", "binary", "--only-section=.text", a, text_ref])
                run(objcopy + ["-O", "binary", "--only-section=.text", b, text_new])
                with open(text_ref, "rb") as ref_handle:
                    ref_text = ref_handle.read()
                with open(text_new, "rb") as new_handle:
                    new_text = new_handle.read()
                if ref_text != new_text:
                    raise AssertionError(".text differs for member %s of %s" % (member, reference))
            archive_members += len(new_members)
            shutil.rmtree(ref_dir)
            shutil.rmtree(new_dir)
        else:
            compare_object(reference, cached, reference)
            objects += 1
print("case 2: %d lone objects and %d archive members equal in symbols, .text and relocations" %
      (objects, archive_members))
PY

# 3. A changed staged source rebuilds exactly one piece; a moved install still hits.
cache3=$scratch/cache3
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$out/hello3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" $glibc_pieces)" 2 build "$scratch/c3-first.trace"
printf '\n/* cache-glibc source change */\n' >>"$install/lib/libc/glibc/stdlib/atexit.c"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$out/hello3" 2>"$scratch/c3-source.trace"
expect_count "case 3 source rebuild builds" "$(count_builds_of "$scratch/c3-source.trace" $glibc_pieces)" 1 build \
    "$scratch/c3-source.trace"
expect_count "case 3 source rebuild hits" "$(count_hits_of "$scratch/c3-source.trace" $glibc_pieces)" 1 hit \
    "$scratch/c3-source.trace"
source_hash=$(digest "$out/hello3")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-gnu "$hello_source" -o "$out/hello3-moved" \
    2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds_of "$scratch/c3-moved.trace" $glibc_pieces)" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits_of "$scratch/c3-moved.trace" $glibc_pieces)" 2 hit "$scratch/c3-moved.trace"
if [ "$(digest "$out/hello3-moved")" != "$source_hash" ]; then
    echo "cache-glibc: moved install changed the program bytes" >&2
    exit 1
fi
echo "case 3: source edit rebuilt nonshared archive once, moved install hit"

# 4. Four simultaneous cold links build each piece once.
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
        echo "cache-glibc: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    if [ "$(digest "$out/race$index")" != "$first_hash" ]; then
        echo "cache-glibc: race link $index bytes differ" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" $glibc_pieces)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" $glibc_pieces)))
done
if [ "$builds" -ne 2 ] || [ "$hits" -ne 6 ]; then
    echo "cache-glibc: four race links had $builds builds and $hits hits, expected 2 and 6" >&2
    exit 1
fi
echo "case 4: four race links built 2 pieces once and hit 6 times"

# 5. Commands that never link with libc succeed with an unusable cache root.
check_lazy_commands x86_64-linux-gnu "$hello_source"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# 6. An unwritable cache root fails a real link with a full diagnostic.
check_unwritable_cache ": failed to build lib" x86_64-linux-gnu "$hello_source"
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 7. Other families' links still succeed alongside the cached glibc pieces.
case7_cache=$scratch/case7-cache
mkdir -p "$case7_cache"
out7=$scratch/out7
mkdir -p "$out7"
export TONIC_GLOBAL_CACHE_DIR=$case7_cache
cd "$out7"
"$tonic" cc -target aarch64-linux-musl -O2 "$programs/hello.c" -o hello-aarch64
"$tonic" cc -target aarch64-linux-musl -O2 -fPIE -pie "$programs/hello.c" -o pie-aarch64
unset TONIC_GLOBAL_CACHE_DIR
cd "$scratch"
echo "case 7: aarch64 musl links succeeded"

# 8. Shell syntax and optional cache and piece-runner suites.
sh -n "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: bootstrap and stage-pieces syntax ok"
echo "cache-glibc: PASS"
