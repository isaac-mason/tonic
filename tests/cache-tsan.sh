#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

targets='x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos'
tsan_linux="libclang_rt.tsan.a libclang_rt.tsan_cxx.a"
tsan_macos="libclang_rt.tsan_osx_dynamic.dylib"
tsan_all="libclang_rt.tsan.a libclang_rt.tsan_cxx.a libclang_rt.tsan_osx_dynamic.dylib"

piece_dir() {
    case $1 in
    x86_64-linux-gnu*) echo x86_64-linux-gnu ;;
    aarch64-linux-gnu*) echo aarch64-linux-gnu ;;
    *) echo "$1" ;;
    esac
}

pieces_for() {
    case $1 in
    *-macos) echo libclang_rt.tsan_osx_dynamic.dylib ;;
    *) echo "libclang_rt.tsan.a libclang_rt.tsan_cxx.a" ;;
    esac
}

reference=$scratch/reference
for target in $targets; do
    dir=$(piece_dir "$target")
    mkdir -p "$reference/$dir"
    for file in $(pieces_for "$target"); do
        cp "$install/lib/$dir/$file" "$reference/$dir/$file"
        rm -f "$install/lib/$dir/$file"
    done
done

cache_file() {
    found=$(find "$1/o" -type f -name "$2" 2>/dev/null)
    if [ -z "$found" ]; then
        echo "cache-tsan: no cached $2 under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-tsan: multiple cached $2 files under $1/o: $found" >&2
        exit 1
    fi
    printf '%s\n' "$found"
}

cache_root() {
    if [ "$1" = x86_64-linux-musl ]; then
        printf '%s\n' "$cache1"
    else
        printf '%s/cache-%s\n' "$scratch" "$1"
    fi
}

link_tsan_cxx() {
    _link_target=$1
    _link_cache=$2
    _link_output=$3
    _link_trace=$4
    case $_link_target in
    *-macos) _link_extra= ;;
    *) _link_extra=--driver-mode=g++ ;;
    esac
    TONIC_GLOBAL_CACHE_DIR=$_link_cache TONIC_CACHE_TRACE=1 \
        "$tonic" c++ $_link_extra -target "$_link_target" -O0 -g -fsanitize=thread \
        "$programs/tsan.cpp" -o "$_link_output" 2>"$_link_trace"
}

# 1. Cold link builds each requested piece once, then a warm hit with identical bytes.
cache1=$scratch/cache-x86_64-linux-musl
hello3=$out/tsan-cxx-x86_64-linux-musl
link_tsan_cxx x86_64-linux-musl "$cache1" "$hello3" "$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" $tsan_linux)" 2 build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" $tsan_linux)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello3")
link_tsan_cxx x86_64-linux-musl "$cache1" "$hello3" "$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" $tsan_linux)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" $tsan_linux)" 2 hit "$scratch/second.trace"
if [ "$(digest "$hello3")" != "$first_hash" ]; then
    echo "cache-tsan: warm link changed the program bytes" >&2
    exit 1
fi
cache_file "$cache1" libclang_rt.tsan.a >/dev/null
cache_file "$cache1" libclang_rt.tsan_cxx.a >/dev/null
echo "case 1: cold link built 2 pieces, warm link hit 2, identical program bytes"

# 2. Every request for every target links and matches the reference install.
for target in $targets; do
    dir=$(piece_dir "$target")
    cache=$(cache_root "$target")
    output=$out/tsan-cxx-$target
    trace=$scratch/trace-$dir.trace
    link_tsan_cxx "$target" "$cache" "$output" "$trace"
    if [ "$target" = x86_64-linux-musl ]; then
        expect_count "case 2 $target builds" "$(count_builds_of "$trace" $(pieces_for "$target"))" 0 build "$trace"
        expect_count "case 2 $target hits" "$(count_hits_of "$trace" $(pieces_for "$target"))" 2 hit "$trace"
    elif [ "$dir" = x86_64-macos ] || [ "$dir" = aarch64-macos ]; then
        expect_count "case 2 $target builds" "$(count_builds_of "$trace" $(pieces_for "$target"))" 1 build "$trace"
        expect_count "case 2 $target hits" "$(count_hits_of "$trace" $(pieces_for "$target"))" 0 hit "$trace"
    else
        expect_count "case 2 $target builds" "$(count_builds_of "$trace" $(pieces_for "$target"))" 2 build "$trace"
        expect_count "case 2 $target hits" "$(count_hits_of "$trace" $(pieces_for "$target"))" 0 hit "$trace"
    fi
    for file in $(pieces_for "$target"); do
        cache_file "$cache" "$file" >/dev/null
    done
    built_seconds=
    while IFS=' ' read -r _ts_digest _ts_action _ts_dir _ts_seconds || [ -n "${_ts_digest:-}" ]; do
        if [ "$_ts_action" = build ]; then
            for _ts_name in $tsan_all; do
                if [ -f "$_ts_dir/$_ts_name" ]; then
                    built_seconds="$built_seconds$_ts_seconds "
                    break
                fi
            done
        fi
    done <"$trace"
    if [ -n "$built_seconds" ]; then
        echo "case 2 $target cold build seconds: $built_seconds"
    fi
    python3 - "$cache" "$reference/$dir" "$llvm_bin" "$tonic" "$scratch" "$target" $(pieces_for "$target") <<'PY'
import os
import subprocess
import sys

cache, reference, llvm_bin, tonic, scratch = sys.argv[1:6]
target = sys.argv[6]
files = sys.argv[7:]

def tool(name, fallback):
    path = os.path.join(llvm_bin, name)
    return [path] if os.path.exists(path) else fallback

ar = tool("llvm-ar", [tonic, "ar"])
nm = tool("llvm-nm", ["nm"])
objcopy = tool("llvm-objcopy", [tonic, "objcopy"])
objdump = tool("llvm-objdump", ["objdump"])

def run(command, **kwargs):
    proc = subprocess.run(command, capture_output=True, text=True, **kwargs)
    if proc.returncode != 0:
        raise AssertionError("%s failed (%d): %s" % (" ".join(command), proc.returncode, proc.stderr))
    return proc

def cached(name):
    matches = []
    for root, _, names in os.walk(os.path.join(cache, "o")):
        if name in names:
            matches.append(os.path.join(root, name))
    if len(matches) != 1:
        raise AssertionError("expected one cached %s under %s/o, found %r" % (name, cache, matches))
    return matches[0]

for name in files:
    new = cached(name)
    ref = os.path.join(reference, name)
    if name.endswith(".dylib"):
        def symbols(path):
            lines = []
            for line in run(nm + ["-g", "--defined-only", path]).stdout.splitlines():
                parts = line.split()
                if len(parts) >= 2:
                    lines.append((parts[-2], parts[-1]))
            return sorted(lines)

        if symbols(ref) != symbols(new):
            raise AssertionError("%s exported symbols differ" % name)

        def sections(path):
            result = []
            for line in run(objdump + ["-h", path]).stdout.splitlines():
                parts = line.split()
                if len(parts) >= 5 and parts[0].isdigit():
                    result.append((parts[1], parts[2], parts[4]))
            return result

        if sections(ref) != sections(new):
            raise AssertionError("%s section sizes or types differ" % name)
        print("case 2 %s %s: exported symbols and sections equal" % (target, name))
        continue

    def members(path):
        proc = run(ar + ["t", path])
        return [line.strip() for line in proc.stdout.splitlines()
                if line.strip() and not line.strip().startswith("__.SYMDEF")]

    new_members = members(new)
    ref_members = members(ref)
    if new_members != ref_members:
        for index, (a, b) in enumerate(zip(new_members, ref_members)):
            if a != b:
                raise AssertionError("%s ar t member %d differs: cache %s, reference %s" % (name, index, a, b))
        raise AssertionError("%s ar t member count differs: cache %d, reference %d" % (name, len(new_members), len(ref_members)))
    tag = name.replace(".", "_")
    new_dir = os.path.join(scratch, "compare-new-" + tag)
    ref_dir = os.path.join(scratch, "compare-ref-" + tag)
    os.makedirs(new_dir, exist_ok=True)
    os.makedirs(ref_dir, exist_ok=True)
    run(ar + ["x", new], cwd=new_dir)
    run(ar + ["x", ref], cwd=ref_dir)
    text_new = os.path.join(scratch, tag + "-new.text")
    text_ref = os.path.join(scratch, tag + "-ref.text")
    for member in new_members:
        a = os.path.join(ref_dir, member)
        b = os.path.join(new_dir, member)
        if run(nm + ["-g", a]).stdout != run(nm + ["-g", b]).stdout:
            raise AssertionError("%s nm -g differs for member %s" % (name, member))
        run(objcopy + ["-O", "binary", "--only-section=.text", a, text_ref])
        run(objcopy + ["-O", "binary", "--only-section=.text", b, text_new])
        with open(text_ref, "rb") as handle:
            ref_text = handle.read()
        with open(text_new, "rb") as handle:
            new_text = handle.read()
        if ref_text != new_text:
            raise AssertionError("%s .text differs for member %s" % (name, member))
    print("case 2 %s %s: %d members equal in ar t, nm -g and .text" % (target, name, len(new_members)))
PY
done
echo "case 2: all six targets linked and matched the reference"

# A moved install still hits with the same cache, including the Darwin dylib dependencies.
moved=$scratch/moved
cp -R "$install" "$moved"
darwin_cache=$(cache_root aarch64-macos)
TONIC_GLOBAL_CACHE_DIR=$darwin_cache TONIC_CACHE_TRACE=1 \
    "$moved/tonic" c++ -target aarch64-macos -O0 -g -fsanitize=thread \
    "$programs/tsan.cpp" -o "$out/tsan-cxx-moved" 2>"$scratch/moved.trace"
expect_count "moved install builds" "$(count_builds_of "$scratch/moved.trace" $tsan_macos)" 0 build "$scratch/moved.trace"
expect_count "moved install hits" "$(count_hits_of "$scratch/moved.trace" $tsan_macos)" 1 hit "$scratch/moved.trace"
echo "case 2 moved: Darwin dylib dependency hit from a moved install"

# 3. Editing one staged header rebuilds only the affected archive; the cxx archive stays hit.
cache3=$scratch/cache3
link_tsan_cxx x86_64-linux-musl "$cache3" "$out/edit-before" "$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" $tsan_linux)" 2 build "$scratch/c3-first.trace"
main_before=$(cache_file "$cache3" libclang_rt.tsan.a)
cxx_before=$(cache_file "$cache3" libclang_rt.tsan_cxx.a)
printf '\n// cache-tsan header change\n' >>"$install/lib/llvm/compiler-rt/lib/tsan/rtl/tsan_fd.h"
link_tsan_cxx x86_64-linux-musl "$cache3" "$out/edit-after" "$scratch/c3-header.trace"
expect_count "case 3 header rebuild builds" "$(count_builds_of "$scratch/c3-header.trace" $tsan_linux)" 1 build "$scratch/c3-header.trace"
expect_count "case 3 header rebuild hits" "$(count_hits_of "$scratch/c3-header.trace" $tsan_linux)" 1 hit "$scratch/c3-header.trace"
main_after=
while IFS=' ' read -r _ts_digest _ts_action _ts_dir _ts_rest || [ -n "${_ts_digest:-}" ]; do
    if [ "$_ts_action" = build ] && [ -f "$_ts_dir/libclang_rt.tsan.a" ]; then
        main_after="$_ts_dir/libclang_rt.tsan.a"
    fi
done <"$scratch/c3-header.trace"
if [ -z "$main_after" ] || [ ! -f "$main_after" ]; then
    echo "cache-tsan: header edit did not build libclang_rt.tsan.a" >&2
    exit 1
fi
if [ "$main_after" = "$main_before" ]; then
    echo "cache-tsan: header edit reused the old libclang_rt.tsan.a entry" >&2
    exit 1
fi
if [ "$(cache_file "$cache3" libclang_rt.tsan_cxx.a)" != "$cxx_before" ]; then
    echo "cache-tsan: unrelated libclang_rt.tsan_cxx.a was rebuilt" >&2
    exit 1
fi
if [ "$(digest "$out/edit-after")" != "$(digest "$out/edit-before")" ]; then
    echo "cache-tsan: comment-only header edit changed the program bytes" >&2
    exit 1
fi
echo "case 3: header edit rebuilt libclang_rt.tsan.a once and kept libclang_rt.tsan_cxx.a hit"

# 3b. Changing a dependency's staged source rebuilds the dylib even though its own sources are unchanged.
cache3b=$scratch/cache3b
link_tsan_cxx aarch64-macos "$cache3b" "$out/dep-before" "$scratch/c3b-first.trace"
expect_count "case 3b first link builds" "$(count_builds_of "$scratch/c3b-first.trace" $tsan_macos)" 1 build "$scratch/c3b-first.trace"
dylib_before=$(cache_file "$cache3b" libclang_rt.tsan_osx_dynamic.dylib)
printf '\n// cache-tsan dependency change\n' >>"$install/lib/llvm/libcxx/src/string.cpp"
link_tsan_cxx aarch64-macos "$cache3b" "$out/dep-after" "$scratch/c3b-second.trace"
expect_count "case 3b dependency change builds" "$(count_builds_of "$scratch/c3b-second.trace" $tsan_macos)" 1 build "$scratch/c3b-second.trace"
expect_count "case 3b dependency change hits" "$(count_hits_of "$scratch/c3b-second.trace" $tsan_macos)" 0 hit "$scratch/c3b-second.trace"
dylib_after=
while IFS=' ' read -r _ts_digest _ts_action _ts_dir _ts_rest || [ -n "${_ts_digest:-}" ]; do
    if [ "$_ts_action" = build ] && [ -f "$_ts_dir/libclang_rt.tsan_osx_dynamic.dylib" ]; then
        dylib_after="$_ts_dir/libclang_rt.tsan_osx_dynamic.dylib"
    fi
done <"$scratch/c3b-second.trace"
if [ -z "$dylib_after" ] || [ "$dylib_after" = "$dylib_before" ]; then
    echo "cache-tsan: dependency change reused the old dylib entry" >&2
    exit 1
fi
echo "case 3b: a changed libc++ archive rebuilt the Darwin dylib"

# 4. A four-process race on a cold cache builds once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target aarch64-macos -O0 -fsanitize=thread "$programs/tsan.c" \
            -o "$out/race$index" 2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-tsan: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" $tsan_macos)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" $tsan_macos)))
done
if [ "$builds" -ne 1 ] || [ "$hits" -ne 3 ]; then
    echo "cache-tsan: four race links had $builds builds and $hits hits, expected 1 and 3" >&2
    exit 1
fi
echo "case 4: four race links built the Darwin dylib once"

# 5. Commands that never link a sanitizer succeed without creating the cache.
check_lazy_commands aarch64-linux-musl "$hello_source"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# 6. An unwritable cache root fails a real sanitizer link with a full diagnostic.
rm -f "$unwritable"
: >"$unwritable"
unwritable_out=$scratch/unwritable-out
rm -rf "$unwritable_out"
mkdir -p "$unwritable_out"
if TONIC_GLOBAL_CACHE_DIR=$unwritable "$tonic" cc -target aarch64-macos -fsanitize=thread "$hello_source" \
    -o "$unwritable_out/hello" >"$unwritable_out/stdout" 2>"$unwritable_stderr"; then
    echo "cache-tsan: sanitizer link with unwritable cache root succeeded" >&2
    exit 1
fi
for needed in ": failed to build lib" "$unwritable" TONIC_GLOBAL_CACHE_DIR aarch64-macos; do
    if ! grep -F -q "$needed" "$unwritable_stderr"; then
        echo "cache-tsan: unwritable cache error missing '$needed':" >&2
        cat "$unwritable_stderr" >&2
        exit 1
    fi
done
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 7. Other families' links still succeed alongside the cached tsan runtimes.
case7_cache=$scratch/case7-cache
mkdir -p "$case7_cache"
out7=$scratch/out7
mkdir -p "$out7"
export TONIC_GLOBAL_CACHE_DIR=$case7_cache
cd "$out7"
"$tonic" cc -target aarch64-linux-musl -O2 "$programs/hello.c" -o hello-aarch64
"$tonic" cc -target aarch64-linux-musl -O2 -fsanitize=undefined "$programs/hello.c" -o ubsan-aarch64
unset TONIC_GLOBAL_CACHE_DIR
cd "$scratch"
echo "case 7: aarch64 musl and ubsan links succeeded"

# 8. Shell syntax and optional cache and piece-runner suites.
sh -n "$here/cache-tsan.sh" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: bootstrap and stage-pieces syntax ok"
echo "cache-tsan: PASS"
