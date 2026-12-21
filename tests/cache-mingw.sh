#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

mingw_pieces="crt2.o dllcrt2.o libmingw32.a"

reference_root=$scratch/reference
for target in x86_64-windows-gnu aarch64-windows-gnu; do
    mkdir -p "$reference_root/$target"
    for piece in crt2.o dllcrt2.o libmingw32.a; do
        cp "$install/lib/$target/$piece" "$reference_root/$target/$piece"
        rm -f "$install/lib/$target/$piece"
    done
done

cached_file() {
    found=$(find "$1/o" -type f -name "$2" 2>/dev/null)
    if [ -z "$found" ]; then
        echo "cache-mingw: no cached $2 under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-mingw: multiple cached $2 files under $1/o: $found" >&2
        exit 1
    fi
    printf '%s\n' "$found"
}

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
hello=$out/hello.exe
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" $mingw_pieces)" 2 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" $mingw_pieces)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" $mingw_pieces)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" $mingw_pieces)" 2 hit "$scratch/second.trace"
if [ "$(digest "$hello")" != "$first_hash" ]; then
    echo "cache-mingw: warm link changed the program bytes" >&2
    exit 1
fi
x86_crt2=$(cached_file "$cache1" crt2.o)
x86_mingw32=$(cached_file "$cache1" libmingw32.a)
echo "case 1: cold build 2, warm hit 0 builds, identical program bytes"

# 2. Every request on both targets, compared with build_pieces output.
cache_aarch_hello=$scratch/cache-aarch-hello
TONIC_GLOBAL_CACHE_DIR=$cache_aarch_hello TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target aarch64-windows-gnu "$hello_source" -o "$out/hello-aarch.exe" \
    2>"$scratch/aarch-hello.trace"
expect_count "aarch64 hello builds" "$(count_builds_of "$scratch/aarch-hello.trace" $mingw_pieces)" 2 build "$scratch/aarch-hello.trace"
expect_count "aarch64 hello hits" "$(count_hits_of "$scratch/aarch-hello.trace" $mingw_pieces)" 0 hit "$scratch/aarch-hello.trace"
aarch_crt2=$(cached_file "$cache_aarch_hello" crt2.o)
aarch_mingw32=$(cached_file "$cache_aarch_hello" libmingw32.a)

cache_x86_dll=$scratch/cache-x86-dll
TONIC_GLOBAL_CACHE_DIR=$cache_x86_dll TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu -fPIC -shared "$programs/library.c" -o "$out/library-x86.dll" \
    2>"$scratch/x86-dll.trace"
expect_count "x86_64 dll builds" "$(count_builds_of "$scratch/x86-dll.trace" $mingw_pieces)" 2 build "$scratch/x86-dll.trace"
expect_count "x86_64 dll hits" "$(count_hits_of "$scratch/x86-dll.trace" $mingw_pieces)" 0 hit "$scratch/x86-dll.trace"
x86_dllcrt2=$(cached_file "$cache_x86_dll" dllcrt2.o)
cached_file "$cache_x86_dll" libmingw32.a >/dev/null

cache_aarch_dll=$scratch/cache-aarch-dll
TONIC_GLOBAL_CACHE_DIR=$cache_aarch_dll TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target aarch64-windows-gnu -fPIC -shared "$programs/library.c" -o "$out/library-aarch.dll" \
    2>"$scratch/aarch-dll.trace"
expect_count "aarch64 dll builds" "$(count_builds_of "$scratch/aarch-dll.trace" $mingw_pieces)" 2 build "$scratch/aarch-dll.trace"
expect_count "aarch64 dll hits" "$(count_hits_of "$scratch/aarch-dll.trace" $mingw_pieces)" 0 hit "$scratch/aarch-dll.trace"
aarch_dllcrt2=$(cached_file "$cache_aarch_dll" dllcrt2.o)
cached_file "$cache_aarch_dll" libmingw32.a >/dev/null

python3 - "$llvm_bin" "$tonic" "$scratch" \
    "$x86_crt2" "$reference_root/x86_64-windows-gnu/crt2.o" object \
    "$x86_dllcrt2" "$reference_root/x86_64-windows-gnu/dllcrt2.o" object \
    "$x86_mingw32" "$reference_root/x86_64-windows-gnu/libmingw32.a" archive \
    "$aarch_crt2" "$reference_root/aarch64-windows-gnu/crt2.o" object \
    "$aarch_dllcrt2" "$reference_root/aarch64-windows-gnu/dllcrt2.o" object \
    "$aarch_mingw32" "$reference_root/aarch64-windows-gnu/libmingw32.a" archive <<'PY'
import os
import shutil
import subprocess
import sys

llvm_bin, tonic, scratch = sys.argv[1:4]
pairs = sys.argv[4:]

def tool(name, fallback):
    path = os.path.join(llvm_bin, name)
    return [path] if os.path.exists(path) else fallback

ar = tool("llvm-ar", [tonic, "ar"])
nm = tool("llvm-nm", ["nm"])
objcopy = tool("llvm-objcopy", [tonic, "objcopy"])
objdump = tool("llvm-objdump", ["objdump", "-r"])

def run(command, **kwargs):
    proc = subprocess.run(command, capture_output=True, text=True, **kwargs)
    if proc.returncode != 0:
        raise AssertionError("%s failed (%d): %s" % (" ".join(command), proc.returncode, proc.stderr))
    return proc

def text_bytes(path, scratch_path):
    run(objcopy + ["--dump-section", ".text=" + scratch_path, path])
    with open(scratch_path, "rb") as handle:
        return handle.read()

def relocations(path):
    lines = run(objdump + ["-r", path]).stdout.splitlines()
    return [line for line in lines if "file format" not in line]

def compare_object(new, ref, member, work):
    ref_symbols = run(nm + ["-g", ref]).stdout
    new_symbols = run(nm + ["-g", new]).stdout
    if ref_symbols != new_symbols:
        raise AssertionError("nm -g differs for %s" % member)
    if text_bytes(ref, os.path.join(work, "ref.text")) != text_bytes(new, os.path.join(work, "new.text")):
        raise AssertionError(".text differs for %s" % member)
    if relocations(ref) != relocations(new):
        raise AssertionError("relocations differ for %s" % member)

def members(path):
    proc = run(ar + ["t", path])
    return [line.strip() for line in proc.stdout.splitlines()
            if line.strip() and not line.strip().startswith("__.SYMDEF")]

work = os.path.join(scratch, "compare")
os.makedirs(work, exist_ok=True)
for index in range(0, len(pairs), 3):
    cached, reference, kind = pairs[index:index + 3]
    target = os.path.basename(os.path.dirname(reference))
    if kind == "object":
        compare_object(cached, reference, os.path.basename(reference), work)
        print("case 2: %s/%s equal in nm -g, .text and relocations" %
              (target, os.path.basename(reference)))
        continue
    new_members = members(cached)
    ref_members = members(reference)
    if new_members != ref_members:
        for member_index, (a, b) in enumerate(zip(new_members, ref_members)):
            if a != b:
                raise AssertionError("ar t member %d differs: cache %s, reference %s" % (member_index, a, b))
        raise AssertionError("ar t member count differs: cache %d, reference %d" % (len(new_members), len(ref_members)))
    new_dir = os.path.join(work, target + "-new")
    ref_dir = os.path.join(work, target + "-ref")
    for directory in (new_dir, ref_dir):
        shutil.rmtree(directory, ignore_errors=True)
        os.makedirs(directory)
    run(ar + ["x", cached], cwd=new_dir)
    run(ar + ["x", reference], cwd=ref_dir)
    for member in new_members:
        compare_object(os.path.join(new_dir, member), os.path.join(ref_dir, member), target + "/" + member, work)
    print("case 2: %s/libmingw32.a %d members equal in ar t, nm -g and .text" % (target, len(new_members)))
PY
echo "case 2: crt2.o, dllcrt2.o and libmingw32.a match the reference on both targets"

# 3. Relink without building; four simultaneous links build each piece once.
cache3=$scratch/cache3
hello3=$out/hello3.exe
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" $mingw_pieces)" 2 build "$scratch/c3-first.trace"
crt3=$(cached_file "$cache3" crt2.o)
mingw3=$(cached_file "$cache3" libmingw32.a)
rm -f "$hello3"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello3" 2>"$scratch/c3-relink.trace"
expect_count "case 3 relink builds" "$(count_builds_of "$scratch/c3-relink.trace" $mingw_pieces)" 0 build "$scratch/c3-relink.trace"
expect_count "case 3 relink hits" "$(count_hits_of "$scratch/c3-relink.trace" $mingw_pieces)" 2 hit "$scratch/c3-relink.trace"
if [ "$(cached_file "$cache3" crt2.o)" != "$crt3" ] || [ "$(cached_file "$cache3" libmingw32.a)" != "$mingw3" ]; then
    echo "cache-mingw: relink changed a cached output path" >&2
    exit 1
fi
if [ "$(digest "$hello3")" != "$first_hash" ]; then
    echo "cache-mingw: relinked program bytes differ" >&2
    exit 1
fi

cache3r=$scratch/cache3r
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache3r TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$out/race$index.exe" \
            2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-mingw: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    if [ "$(digest "$out/race$index.exe")" != "$first_hash" ]; then
        echo "cache-mingw: race link $index bytes differ" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" $mingw_pieces)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" $mingw_pieces)))
done
if [ "$builds" -ne 2 ] || [ "$hits" -ne 6 ]; then
    echo "cache-mingw: four race links had $builds builds and $hits hits, expected 2 and 6" >&2
    exit 1
fi
echo "case 3: relink hit, four race links built crt2.o and libmingw32.a once each"

# 4. A changed staged source rebuilds only its piece; a moved install still hits.
cache4=$scratch/cache4
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$out/hello4.exe" 2>"$scratch/c4-first.trace"
expect_count "case 4 first link builds" "$(count_builds_of "$scratch/c4-first.trace" $mingw_pieces)" 2 build "$scratch/c4-first.trace"
printf '\n/* cache-mingw source change */\n' >>"$install/lib/libc/mingw/crt/crtexe.c"
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$out/hello4.exe" 2>"$scratch/c4-source.trace"
expect_count "case 4 source rebuild builds" "$(count_builds_of "$scratch/c4-source.trace" $mingw_pieces)" 1 build "$scratch/c4-source.trace"
expect_count "case 4 source rebuild hits" "$(count_hits_of "$scratch/c4-source.trace" $mingw_pieces)" 1 hit "$scratch/c4-source.trace"
source_hash=$(digest "$out/hello4.exe")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$out/hello4-moved.exe" 2>"$scratch/c4-moved.trace"
expect_count "case 4 moved link builds" "$(count_builds_of "$scratch/c4-moved.trace" $mingw_pieces)" 0 build "$scratch/c4-moved.trace"
expect_count "case 4 moved link hits" "$(count_hits_of "$scratch/c4-moved.trace" $mingw_pieces)" 2 hit "$scratch/c4-moved.trace"
if [ "$(digest "$out/hello4-moved.exe")" != "$source_hash" ]; then
    echo "cache-mingw: moved install changed the program bytes" >&2
    exit 1
fi
echo "case 4: source edit rebuilt crt2.o once, moved install hit"

# 5. Commands that never link succeed with an unusable cache root. The COFF
#    lld driver rejects -r even in the reference compiler, so the helper's -r
#    check runs on a target whose lld accepts it; the Windows compile-only
#    commands are checked separately with the same unusable root.
check_lazy_commands x86_64-linux-musl "$hello_source"
_lazy_bad=/nonexistent/x
_lazy_out=$scratch/lazy-windows
rm -rf "$_lazy_out"
mkdir -p "$_lazy_out"
TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" --version >/dev/null
TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target x86_64-windows-gnu -### "$hello_source" >/dev/null 2>"$_lazy_out/hash.txt"
TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target x86_64-windows-gnu -E "$hello_source" -o "$_lazy_out/hello.i"
TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target x86_64-windows-gnu -S "$hello_source" -o "$_lazy_out/hello.s"
TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target x86_64-windows-gnu -c "$hello_source" -o "$_lazy_out/hello.o"
if [ -e "$_lazy_bad" ]; then
    echo "cache: cache path $_lazy_bad was created" >&2
    exit 1
fi
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# 6. An unwritable cache root fails a real link with a full diagnostic.
check_unwritable_cache ": failed to build lib" x86_64-windows-gnu "$hello_source"
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 7. Other families' links and the Windows EXE/DLL links still succeed.
case7_cache=$scratch/case7-cache
mkdir -p "$case7_cache"
out7=$scratch/out7
mkdir -p "$out7"
TONIC_GLOBAL_CACHE_DIR=$case7_cache \
    "$tonic" cc -target aarch64-linux-musl -O2 "$programs/hello.c" -o "$out7/hello-aarch64-musl"
case7_windows=$scratch/case7-windows-cache
for target in x86_64-windows-gnu aarch64-windows-gnu; do
    TONIC_GLOBAL_CACHE_DIR=$case7_windows "$tonic" cc -target "$target" -O2 "$programs/hello.c" -o "$out7/hello-$target.exe"
    TONIC_GLOBAL_CACHE_DIR=$case7_windows "$tonic" cc -target "$target" -O2 "$programs/threads.c" -o "$out7/threads-$target.exe"
    TONIC_GLOBAL_CACHE_DIR=$case7_windows "$tonic" c++ -target "$target" -O2 "$programs/cxx.cpp" -o "$out7/cxx-$target.exe"
    (cd "$programs" && TONIC_GLOBAL_CACHE_DIR=$case7_windows "$tonic" cc -target "$target" -O2 -g hello.c -o "$out7/hello-debug-$target.exe")
    TONIC_GLOBAL_CACHE_DIR=$case7_windows "$tonic" cc -target "$target" -O2 -fPIC -shared "$programs/library.c" -o "$out7/library-$target.dll"
done
echo "case 7: aarch64 musl link and Windows EXE/DLL links passed"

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
echo "cache-mingw: PASS"
