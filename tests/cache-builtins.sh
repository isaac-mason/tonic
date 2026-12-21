#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

targets="x86_64-linux-none aarch64-linux-none x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu wasm32-freestanding wasm64-freestanding"
refs=$scratch/references
archives=$scratch/archives
mkdir -p "$refs" "$archives"
for target in $targets; do
    cp "$install/lib/$target/libcompiler_rt.a" "$refs/$target.a"
    rm -f "$install/lib/$target/libcompiler_rt.a"
done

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
expect_count "first link builds" "$(count_builds "$scratch/first.trace")" 1 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits "$scratch/first.trace")" 0 hit "$scratch/first.trace"
first_hash=$(digest "$bare")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$bare" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds "$scratch/second.trace")" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits "$scratch/second.trace")" 1 hit "$scratch/second.trace"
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

# 2. Every target links and its cached archive matches build_pieces output.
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
    archive=$(cache_archive "$cachedir")
    cp "$archive" "$archives/$target.a"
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

python3 - "$refs" "$archives" "$targets" "$llvm_bin" "$tonic" "$scratch" <<'PY'
import os
import subprocess
import sys

refs, archives, targets, llvm_bin, tonic, scratch = sys.argv[1:7]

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

def section_bytes(obj, target, destination):
    if os.path.exists(destination):
        os.remove(destination)
    if target.endswith("-windows-gnu"):
        command = objcopy + ["--dump-section=.text=" + destination, obj]
    elif target.endswith("-freestanding"):
        command = objcopy + ["--dump-section=CODE=" + destination, obj]
    else:
        run(objcopy + ["-O", "binary", "--only-section=.text", obj, destination])
        return
    proc = subprocess.run(command, capture_output=True, text=True)
    if proc.returncode == 0:
        return
    if "not found" in proc.stderr:
        with open(destination, "wb"):
            pass
        return
    raise AssertionError("%s failed (%d): %s" % (" ".join(command), proc.returncode, proc.stderr))

total = 0
for target in targets.split():
    archive = os.path.join(archives, target + ".a")
    reference = os.path.join(refs, target + ".a")
    new_members = members(archive)
    ref_members = members(reference)
    if new_members != ref_members:
        for index, (a, b) in enumerate(zip(new_members, ref_members)):
            if a != b:
                raise AssertionError("%s: ar t member %d differs: cache %s, reference %s" % (target, index, a, b))
        raise AssertionError("%s: ar t member count differs: cache %d, reference %d" %
                             (target, len(new_members), len(ref_members)))
    new_dir = os.path.join(scratch, "compare-new-" + target)
    ref_dir = os.path.join(scratch, "compare-ref-" + target)
    os.makedirs(new_dir)
    os.makedirs(ref_dir)
    run(ar + ["x", archive], cwd=new_dir)
    run(ar + ["x", reference], cwd=ref_dir)
    text_new = os.path.join(new_dir, "text.bin")
    text_ref = os.path.join(ref_dir, "text.bin")
    for member in new_members:
        a = os.path.join(ref_dir, member)
        b = os.path.join(new_dir, member)
        if run(nm + ["-g", a]).stdout != run(nm + ["-g", b]).stdout:
            raise AssertionError("%s: nm -g differs for member %s" % (target, member))
        section_bytes(a, target, text_ref)
        section_bytes(b, target, text_new)
        with open(text_ref, "rb") as handle:
            ref_text = handle.read()
        with open(text_new, "rb") as handle:
            new_text = handle.read()
        if ref_text != new_text:
            raise AssertionError("%s: .text differs for member %s" % (target, member))
    total += len(new_members)
    print("case 2 %s: %d members equal in ar t, nm -g and .text" % (target, len(new_members)))
print("case 2: %d members equal across %d targets" % (total, len(targets.split())))
PY

# 3. A changed staged source rebuilds once; a moved install still hits.
cache3=$scratch/cache3
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$out/bare3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds "$scratch/c3-first.trace")" 1 build "$scratch/c3-first.trace"
archive3=$(cache_archive "$cache3")
printf '\n/* cache-builtins source change */\n' >>"$install/lib/llvm/compiler-rt/lib/builtins/absvdi2.c"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$out/bare3" 2>"$scratch/c3-source.trace"
expect_count "case 3 source rebuild builds" "$(count_builds "$scratch/c3-source.trace")" 1 build "$scratch/c3-source.trace"
expect_count "case 3 source rebuild hits" "$(count_hits "$scratch/c3-source.trace")" 0 hit "$scratch/c3-source.trace"
if [ "$(find "$cache3/o" -type f -name libcompiler_rt.a | wc -l | tr -d ' ')" -ne 2 ]; then
    echo "cache-builtins: source edit did not create a second cache entry" >&2
    exit 1
fi
source_hash=$(digest "$out/bare3")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-linux-none "$scratch/bare.c" -o "$out/bare3-moved" 2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds "$scratch/c3-moved.trace")" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits "$scratch/c3-moved.trace")" 1 hit "$scratch/c3-moved.trace"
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
    builds=$((builds + $(count_builds "$scratch/race$index.trace")))
    hits=$((hits + $(count_hits "$scratch/race$index.trace")))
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

# 7. Other shipped pieces still resolve for the links.
for probe in "$install/lib/x86_64-linux-musl/crt1.o" "$install/lib/x86_64-linux-gnu/glibc-2.34/crt1.o" \
    "$install/lib/x86_64-windows-gnu/crt2.o" "$install/lib/x86_64-linux-musl/libc.so" \
    "$install/lib/aarch64-macos/libc++.a"; do
    if [ ! -f "$probe" ]; then
        echo "cache-builtins: shipped piece missing: $probe" >&2
        exit 1
    fi
done
fresh=$scratch/cache-other
TONIC_GLOBAL_CACHE_DIR=$fresh \
    "$tonic" cc -target x86_64-linux-gnu "$scratch/hosted.c" -o "$out/hosted-gnu"
echo "case 7: shipped glibc pieces still resolve and link"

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
