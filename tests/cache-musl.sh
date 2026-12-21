#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

reference=$scratch/reference
mkdir -p "$reference"
for target in x86_64-linux-musl aarch64-linux-musl; do
    mkdir -p "$reference/$target"
    for piece in crt1.o rcrt1.o Scrt1.o libc.a libc_pic.a libc.so; do
        cp "$install/lib/$target/$piece" "$reference/$target/$piece"
        rm -f "$install/lib/$target/$piece"
    done
done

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
expect_count "first link builds" "$(count_builds "$scratch/first.trace")" 2 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits "$scratch/first.trace")" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds "$scratch/second.trace")" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits "$scratch/second.trace")" 2 hit "$scratch/second.trace"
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
expect_count "case 2 first link builds" "$(count_builds "$scratch/c2-first.trace")" 2 build "$scratch/c2-first.trace"
archive2=$(cache_output "$cache2" libc.a)
crt2=$(cache_output "$cache2" crt1.o)
rm -f "$hello2"
TONIC_GLOBAL_CACHE_DIR=$cache2 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$hello2" 2>"$scratch/c2-relink.trace"
expect_count "case 2 relink builds" "$(count_builds "$scratch/c2-relink.trace")" 0 build "$scratch/c2-relink.trace"
expect_count "case 2 relink hits" "$(count_hits "$scratch/c2-relink.trace")" 2 hit "$scratch/c2-relink.trace"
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
    builds=$((builds + $(count_builds "$scratch/race$index.trace")))
    hits=$((hits + $(count_hits "$scratch/race$index.trace")))
done
if [ "$builds" -ne 2 ] || [ "$hits" -ne 6 ]; then
    echo "cache-musl: four race links had $builds builds and $hits hits, expected 2 and 6" >&2
    exit 1
fi
archive2r=$(cache_output "$cache2r" libc.a)
echo "case 2: relink hit, four race links built $archive2r once"

# 3. Every request on both targets links, then matches build_pieces output.
for target in x86_64-linux-musl aarch64-linux-musl; do
    cache3=$scratch/cache3-$target
    TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O2 "$hello_source" -o "$out/links-static-$target" \
        2>"$scratch/c3-$target-static.trace"
    expect_count "case 3 $target static builds" "$(count_builds "$scratch/c3-$target-static.trace")" 2 build "$scratch/c3-$target-static.trace"
    TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O2 -fPIE -pie "$hello_source" -o "$out/links-pie-$target" \
        2>"$scratch/c3-$target-pie.trace"
    expect_count "case 3 $target static pie builds" "$(count_builds "$scratch/c3-$target-pie.trace")" 2 build "$scratch/c3-$target-pie.trace"
    TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O2 -dynamic "$hello_source" -o "$out/links-dynamic-$target" \
        2>"$scratch/c3-$target-dynamic.trace"
    expect_count "case 3 $target dynamic builds" "$(count_builds "$scratch/c3-$target-dynamic.trace")" 1 build "$scratch/c3-$target-dynamic.trace"
    expect_count "case 3 $target dynamic hits" "$(count_hits "$scratch/c3-$target-dynamic.trace")" 1 hit "$scratch/c3-$target-dynamic.trace"
    TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$target" -O2 -fPIE -pie -dynamic "$hello_source" -o "$out/links-dynamic-pie-$target" \
        2>"$scratch/c3-$target-dynamic-pie.trace"
    expect_count "case 3 $target dynamic pie builds" "$(count_builds "$scratch/c3-$target-dynamic-pie.trace")" 1 build "$scratch/c3-$target-dynamic-pie.trace"
    expect_count "case 3 $target dynamic pie hits" "$(count_hits "$scratch/c3-$target-dynamic-pie.trace")" 1 hit "$scratch/c3-$target-dynamic-pie.trace"
    for piece in crt1.o rcrt1.o Scrt1.o libc.a libc_pic.a libc.so; do
        cache_output "$cache3" "$piece" >/dev/null
    done
    python3 - "$target" "$cache3" "$reference/$target" "$llvm_bin" "$tonic" "$scratch" <<'PY'
import os
import subprocess
import sys
import tempfile

target, cache, reference, llvm_bin, tonic, scratch = sys.argv[1:7]
pieces = ["crt1.o", "rcrt1.o", "Scrt1.o", "libc.a", "libc_pic.a", "libc.so"]

def tool(name, fallback):
    path = os.path.join(llvm_bin, name)
    return [path] if os.path.exists(path) else fallback

ar = tool("llvm-ar", [tonic, "ar"])
nm = tool("llvm-nm", ["nm"])
objcopy = tool("llvm-objcopy", [tonic, "objcopy"])
readelf = tool("llvm-readelf", ["readelf"])

def run(command, **kwargs):
    proc = subprocess.run(command, capture_output=True, text=True, **kwargs)
    if proc.returncode != 0:
        raise AssertionError("%s failed (%d): %s" % (" ".join(command), proc.returncode, proc.stderr))
    return proc

cached = {}
for root, dirs, files in os.walk(os.path.join(cache, "o")):
    for name in files:
        if name in pieces:
            cached.setdefault(name, []).append(os.path.join(root, name))
for piece in pieces:
    paths = cached.get(piece, [])
    if len(paths) != 1:
        raise AssertionError("%s: expected one cached %s, found %r" % (target, piece, paths))
    cached[piece] = paths[0]

def compare_text(new_path, ref_path, label):
    directory = tempfile.mkdtemp(dir=scratch)
    new_text = os.path.join(directory, "new.text")
    ref_text = os.path.join(directory, "ref.text")
    run(objcopy + ["-O", "binary", "--only-section=.text", new_path, new_text])
    run(objcopy + ["-O", "binary", "--only-section=.text", ref_path, ref_text])
    with open(new_text, "rb") as handle:
        new_bytes = handle.read()
    with open(ref_text, "rb") as handle:
        ref_bytes = handle.read()
    if new_bytes != ref_bytes:
        raise AssertionError("%s: .text differs for %s" % (target, label))

def members(path):
    proc = run(ar + ["t", path])
    return [line.strip() for line in proc.stdout.splitlines()
            if line.strip() and not line.strip().startswith("__.SYMDEF")]

def compare_archive(new_path, ref_path, name):
    new_members = members(new_path)
    ref_members = members(ref_path)
    if new_members != ref_members:
        for index, (a, b) in enumerate(zip(new_members, ref_members)):
            if a != b:
                raise AssertionError("%s: %s ar t member %d differs: cache %s, reference %s" % (target, name, index, a, b))
        raise AssertionError("%s: %s ar t member count differs: cache %d, reference %d" % (target, name, len(new_members), len(ref_members)))
    directory = tempfile.mkdtemp(dir=scratch)
    new_dir = os.path.join(directory, "new")
    ref_dir = os.path.join(directory, "ref")
    os.makedirs(new_dir)
    os.makedirs(ref_dir)
    run(ar + ["x", new_path], cwd=new_dir)
    run(ar + ["x", ref_path], cwd=ref_dir)
    for member in new_members:
        a = os.path.join(ref_dir, member)
        b = os.path.join(new_dir, member)
        if run(nm + ["-g", a]).stdout != run(nm + ["-g", b]).stdout:
            raise AssertionError("%s: %s nm -g differs for member %s" % (target, name, member))
        compare_text(b, a, "%s member %s" % (name, member))
    print("case 3 %s %s: %d members equal in ar t, nm -g and .text" % (target, name, len(new_members)))

def compare_object(new_path, ref_path, name):
    if run(nm + ["-g", new_path]).stdout != run(nm + ["-g", ref_path]).stdout:
        raise AssertionError("%s: symbols differ for %s" % (target, name))
    if run(readelf + ["-r", new_path]).stdout != run(readelf + ["-r", ref_path]).stdout:
        raise AssertionError("%s: relocations differ for %s" % (target, name))
    compare_text(new_path, ref_path, name)
    print("case 3 %s %s: .text, symbols and relocations equal" % (target, name))

def dynamic_symbols(path):
    result = []
    for line in run(nm + ["--defined-only", "-D", path]).stdout.splitlines():
        parts = line.split()
        if not parts:
            continue
        if len(parts) >= 3:
            result.append((parts[-2], parts[-1]))
        else:
            result.append(tuple(parts))
    return result

section_types = {
    "PROGBITS", "NOBITS", "SYMTAB", "STRTAB", "RELA", "REL", "HASH", "DYNAMIC",
    "NOTE", "DYNSYM", "GNU_HASH", "VERNEED", "VERSYM", "VERDEF", "INIT_ARRAY",
    "FINI_ARRAY", "PREINIT_ARRAY", "NULL", "GNU_ATTRIBUTES", "GNU_HASH",
}

def section_sizes(path):
    result = []
    for line in run(readelf + ["-SW", path]).stdout.splitlines():
        stripped = line.strip()
        if not stripped.startswith("[") or "]" not in stripped:
            continue
        rest = stripped.split("]", 1)[1].split()
        if len(rest) < 5 or rest[0] == "Name":
            continue
        if rest[0] in section_types:
            if len(rest) < 8:
                continue
            name = ""
            size = rest[3]
        else:
            if len(rest) < 10:
                continue
            name = rest[0]
            size = rest[4]
        try:
            int(size, 16)
        except ValueError:
            continue
        result.append((name, size.lower()))
    return result

def compare_stub(new_path, ref_path):
    if dynamic_symbols(new_path) != dynamic_symbols(ref_path):
        raise AssertionError("%s: exported symbols differ for libc.so" % target)
    if section_sizes(new_path) != section_sizes(ref_path):
        raise AssertionError("%s: section sizes differ for libc.so" % target)
    print("case 3 %s libc.so: exported symbols and section sizes equal" % target)

for piece in pieces:
    new_path = cached[piece]
    ref_path = os.path.join(reference, piece)
    if piece in ("libc.a", "libc_pic.a"):
        compare_archive(new_path, ref_path, piece)
    elif piece == "libc.so":
        compare_stub(new_path, ref_path)
    else:
        compare_object(new_path, ref_path, piece)
PY
done

# 4. A changed staged header rebuilds once; a moved install still hits.
cache4=$scratch/cache4
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4" 2>"$scratch/c4-first.trace"
expect_count "case 4 first link builds" "$(count_builds "$scratch/c4-first.trace")" 2 build "$scratch/c4-first.trace"
printf '\n/* cache-musl header change */\n' >>"$install/lib/libc/musl/include/stdio.h"
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4" 2>"$scratch/c4-header.trace"
expect_count "case 4 header rebuild builds" "$(count_builds "$scratch/c4-header.trace")" 2 build "$scratch/c4-header.trace"
expect_count "case 4 header rebuild hits" "$(count_hits "$scratch/c4-header.trace")" 0 hit "$scratch/c4-header.trace"
header_hash=$(digest "$out/hello4")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-musl "$hello_source" -o "$out/hello4-moved" 2>"$scratch/c4-moved.trace"
expect_count "case 4 moved link builds" "$(count_builds "$scratch/c4-moved.trace")" 0 build "$scratch/c4-moved.trace"
expect_count "case 4 moved link hits" "$(count_hits "$scratch/c4-moved.trace")" 2 hit "$scratch/c4-moved.trace"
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
check_unwritable_cache crt1.o x86_64-linux-musl "$hello_source"
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"
check_unwritable_cache crt1.o aarch64-linux-musl "$hello_source"

# 7. Other families keep resolving from shipped files while every musl piece links.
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
for cached in $(find "$case7_cache/o" -type f ! -path '*/deps/*'); do
    case $(basename "$cached") in
    crt1.o | rcrt1.o | Scrt1.o | libc.a | libc_pic.a | libc.so) ;;
    *)
        echo "cache-musl: unexpected cached output $cached" >&2
        exit 1
        ;;
    esac
done
for target in x86_64-linux-musl aarch64-linux-musl; do
    for piece in crt1.o rcrt1.o Scrt1.o libc.a libc_pic.a libc.so; do
        if [ -e "$install/lib/$target/$piece" ]; then
            echo "cache-musl: shipped $target/$piece was restored" >&2
            exit 1
        fi
    done
    for piece in libcompiler_rt.a libc++.a libc++abi.a libunwind.a; do
        if [ ! -e "$install/lib/$target/$piece" ]; then
            echo "cache-musl: shipped $target/$piece is missing" >&2
            exit 1
        fi
    done
done
echo "case 7: both musl targets linked with cached pieces, other families shipped"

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
