#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

targets='x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-windows-gnu'
asan_names='libclang_rt.asan_static.a libclang_rt.asan.a libclang_rt.asan_cxx.a libclang_rt.asan_osx_dynamic.dylib libclang_rt.asan_dynamic-x86_64.dll libclang_rt.asan_dynamic-x86_64.dll.a libclang_rt.asan_dynamic_runtime_thunk-x86_64.a'

piece_dir() {
    case $1 in
    x86_64-linux-gnu*) echo x86_64-linux-gnu ;;
    aarch64-linux-gnu*) echo aarch64-linux-gnu ;;
    *) echo "$1" ;;
    esac
}

pieces_for() {
    case $1 in
    *-macos) echo libclang_rt.asan_osx_dynamic.dylib ;;
    *-windows-*)
        echo libclang_rt.asan_dynamic-x86_64.dll libclang_rt.asan_dynamic-x86_64.dll.a libclang_rt.asan_dynamic_runtime_thunk-x86_64.a
        ;;
    *) echo "libclang_rt.asan_static.a libclang_rt.asan.a libclang_rt.asan_cxx.a" ;;
    esac
}

extension_for() {
    case $1 in
    *-windows-*) echo .exe ;;
    *) echo ;;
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
        echo "cache-asan: no cached $2 under $1/o" >&2
        exit 1
    fi
    if [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" -ne 1 ]; then
        echo "cache-asan: multiple cached $2 files under $1/o: $found" >&2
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

family_lines() {
    _fl_action=$1
    _fl_trace=$2
    _fl_total=0
    while read -r _fl_digest _fl_got _fl_dir _fl_rest || [ -n "$_fl_got" ]; do
        [ "$_fl_got" = "$_fl_action" ] || continue
        for _fl_name in $asan_names; do
            if [ -f "$_fl_dir/$_fl_name" ]; then
                _fl_total=$((_fl_total + 1))
                break
            fi
        done
    done < "$_fl_trace"
    printf '%s\n' "$_fl_total"
}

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

link_c() {
    _lc_target=$1
    _lc_cache=$2
    _lc_output=$3
    _lc_trace=$4
    TONIC_GLOBAL_CACHE_DIR=$_lc_cache TONIC_CACHE_TRACE=1 \
        "$tonic" cc -target "$_lc_target" -O0 -g -fsanitize=address \
        "$programs/asan.c" -o "$_lc_output" 2>"$_lc_trace"
}

link_cxx() {
    _lx_target=$1
    _lx_cache=$2
    _lx_output=$3
    _lx_trace=$4
    TONIC_GLOBAL_CACHE_DIR=$_lx_cache TONIC_CACHE_TRACE=1 \
        "$tonic" c++ -target "$_lx_target" -O0 -g -fsanitize=address -fsanitize-link-c++-runtime \
        "$programs/asan.cpp" -o "$_lx_output" 2>"$_lx_trace"
}

# 1. Cold link builds each requested piece once, then a warm hit with identical bytes.
cache1=$scratch/cache-x86_64-linux-musl
hello1=$out/asan-c-x86_64-linux-musl
link_c x86_64-linux-musl "$cache1" "$hello1" "$scratch/first.trace"
expect_count "first link builds" "$(family_lines build "$scratch/first.trace")" 2 build "$scratch/first.trace"
expect_count "first link hits" "$(family_lines hit "$scratch/first.trace")" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello1")
link_c x86_64-linux-musl "$cache1" "$hello1" "$scratch/second.trace"
expect_count "second link builds" "$(family_lines build "$scratch/second.trace")" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(family_lines hit "$scratch/second.trace")" 2 hit "$scratch/second.trace"
if [ "$(digest "$hello1")" != "$first_hash" ]; then
    echo "cache-asan: warm link changed the program bytes" >&2
    exit 1
fi
for name in libclang_rt.asan_static.a libclang_rt.asan.a; do
    path=$(cache_file "$cache1" "$name")
    case $path in
    "$cache1"/o/*/"$name") ;;
    *)
        echo "cache-asan: cached $name outside o/<digest>: $path" >&2
        exit 1
        ;;
    esac
done
echo "case 1: cold link built 2 pieces, warm link hit 2, identical program bytes"

# 2. Every request for every target links and matches the reference install.
pairs=$scratch/pairs
: >"$pairs"
for target in $targets; do
    dir=$(piece_dir "$target")
    cache=$(cache_root "$target")
    extension=$(extension_for "$target")
    c_trace=$scratch/c-$target.trace
    cxx_trace=$scratch/cxx-$target.trace
    link_c "$target" "$cache" "$out/asan-c-$target$extension" "$c_trace"
    link_cxx "$target" "$cache" "$out/asan-cxx-$target$extension" "$cxx_trace"
    case $target in
    x86_64-linux-musl)
        c_builds=0
        c_hits=2
        cxx_builds=1
        cxx_hits=2
        ;;
    *-linux-*)
        c_builds=2
        c_hits=0
        cxx_builds=1
        cxx_hits=2
        ;;
    *-macos)
        c_builds=1
        c_hits=0
        cxx_builds=0
        cxx_hits=1
        ;;
    *-windows-*)
        c_builds=2
        c_hits=0
        cxx_builds=0
        cxx_hits=2
        ;;
    esac
    expect_count "case 2 $target C builds" "$(family_lines build "$c_trace")" "$c_builds" build "$c_trace"
    expect_count "case 2 $target C hits" "$(family_lines hit "$c_trace")" "$c_hits" hit "$c_trace"
    expect_count "case 2 $target C++ builds" "$(family_lines build "$cxx_trace")" "$cxx_builds" build "$cxx_trace"
    expect_count "case 2 $target C++ hits" "$(family_lines hit "$cxx_trace")" "$cxx_hits" hit "$cxx_trace"
    cat "$c_trace" "$cxx_trace" >"$scratch/all-$target.trace"
    timing=
    for name in $(pieces_for "$target"); do
        path=$(cache_file "$cache" "$name")
        printf '%s|%s|%s|%s\n' "$target/$name" "$path" "$reference/$dir/$name" "$name" >>"$pairs"
        timing="$timing $name=$(build_seconds "$scratch/all-$target.trace" "$name")s"
    done
    echo "case 2 $target cold build seconds:$timing"
done
python3 - "$llvm_bin" "$tonic" "$scratch" "$pairs" <<'PY'
import os
import subprocess
import sys

llvm_bin, tonic, scratch, pairs = sys.argv[1:5]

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

def symbols(path):
    lines = []
    for line in run(nm + ["-g", "--defined-only", path]).stdout.splitlines():
        parts = line.split()
        if len(parts) >= 2:
            lines.append((parts[-2], parts[-1]))
    return sorted(lines)

def sections(path):
    result = []
    for line in run(objdump + ["-h", path]).stdout.splitlines():
        parts = line.split()
        if len(parts) >= 5 and parts[0].isdigit():
            result.append((parts[1], parts[2], parts[4]))
    return result

def members(path):
    proc = run(ar + ["t", path])
    return [line.strip() for line in proc.stdout.splitlines()
            if line.strip() and not line.strip().startswith("__.SYMDEF")]

with open(pairs) as handle:
    entries = [line.rstrip("\n").split("|") for line in handle if line.strip()]
for index, (label, new, ref, name) in enumerate(entries):
    if name.endswith(".dylib") or name.endswith(".dll"):
        if symbols(ref) != symbols(new):
            raise AssertionError("%s exported symbols differ" % label)
        if sections(ref) != sections(new):
            raise AssertionError("%s section sizes or types differ" % label)
        print("%s: exported symbols and sections equal" % label)
        continue
    new_members = members(new)
    ref_members = members(ref)
    if new_members != ref_members:
        for position, (a, b) in enumerate(zip(new_members, ref_members)):
            if a != b:
                raise AssertionError("%s ar t member %d differs: cache %s, reference %s" % (label, position, a, b))
        raise AssertionError("%s ar t member count differs: cache %d, reference %d" % (label, len(new_members), len(ref_members)))
    if len(set(new_members)) != len(new_members):
        if run(nm + ["-g", ref]).stdout != run(nm + ["-g", new]).stdout:
            raise AssertionError("%s nm -g differs across duplicate-named members" % label)
        print("%s: %d members equal in ar t and nm -g" % (label, len(new_members)))
        continue
    new_dir = os.path.join(scratch, "compare-%d-new" % index)
    ref_dir = os.path.join(scratch, "compare-%d-ref" % index)
    os.makedirs(new_dir)
    os.makedirs(ref_dir)
    run(ar + ["x", new], cwd=new_dir)
    run(ar + ["x", ref], cwd=ref_dir)
    text_new = os.path.join(scratch, "compare-%d-new.text" % index)
    text_ref = os.path.join(scratch, "compare-%d-ref.text" % index)
    for member in new_members:
        a = os.path.join(ref_dir, member)
        b = os.path.join(new_dir, member)
        if run(nm + ["-g", a]).stdout != run(nm + ["-g", b]).stdout:
            raise AssertionError("%s nm -g differs for member %s" % (label, member))
        run(objcopy + ["-O", "binary", "--only-section=.text", a, text_ref])
        run(objcopy + ["-O", "binary", "--only-section=.text", b, text_new])
        with open(text_ref, "rb") as handle:
            ref_text = handle.read()
        with open(text_new, "rb") as handle:
            new_text = handle.read()
        if ref_text != new_text:
            raise AssertionError("%s .text differs for member %s" % (label, member))
    print("%s: %d members equal in ar t, nm -g and .text" % (label, len(new_members)))
PY
echo "case 2: all seven targets linked and matched the reference"

# A moved install still hits with the same cache, including the Darwin dylib dependencies.
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$scratch/cache-aarch64-macos TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target aarch64-macos -O0 -g -fsanitize=address \
    "$programs/asan.c" -o "$out/asan-c-moved" 2>"$scratch/moved.trace"
expect_count "moved install builds" "$(family_lines build "$scratch/moved.trace")" 0 build "$scratch/moved.trace"
expect_count "moved install hits" "$(family_lines hit "$scratch/moved.trace")" 1 hit "$scratch/moved.trace"
echo "case 2 moved: Darwin dylib dependency hit from a moved install"

# 3. Editing one staged source rebuilds only the affected archive; the static archive stays hit.
cache3=$scratch/cache3
link_c x86_64-linux-musl "$cache3" "$out/edit-before" "$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(family_lines build "$scratch/c3-first.trace")" 2 build "$scratch/c3-first.trace"
static_before=$(cache_file "$cache3" libclang_rt.asan_static.a)
main_before=$(cache_file "$cache3" libclang_rt.asan.a)
printf '\n// cache-asan source change\n' >>"$install/lib/llvm/compiler-rt/lib/asan/asan_rtl.cpp"
link_c x86_64-linux-musl "$cache3" "$out/edit-after" "$scratch/c3-source.trace"
expect_count "case 3 source edit builds" "$(family_lines build "$scratch/c3-source.trace")" 1 build "$scratch/c3-source.trace"
expect_count "case 3 source edit hits" "$(family_lines hit "$scratch/c3-source.trace")" 1 hit "$scratch/c3-source.trace"
main_after=$(awk '$2 == "build" {print $3}' "$scratch/c3-source.trace" | head -n 1)/libclang_rt.asan.a
if [ ! -f "$main_after" ]; then
    echo "cache-asan: source edit did not build libclang_rt.asan.a" >&2
    exit 1
fi
if [ "$main_after" = "$main_before" ]; then
    echo "cache-asan: source edit reused the old libclang_rt.asan.a entry" >&2
    exit 1
fi
if [ "$(cache_file "$cache3" libclang_rt.asan_static.a)" != "$static_before" ]; then
    echo "cache-asan: unrelated libclang_rt.asan_static.a was rebuilt" >&2
    exit 1
fi
if [ "$(digest "$out/edit-after")" != "$(digest "$out/edit-before")" ]; then
    echo "cache-asan: comment-only source edit changed the program bytes" >&2
    exit 1
fi
moved3=$scratch/moved3
cp -R "$install" "$moved3"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved3/tonic" cc -target x86_64-linux-musl -O0 -g -fsanitize=address \
    "$programs/asan.c" -o "$out/edit-moved" 2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(family_lines build "$scratch/c3-moved.trace")" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(family_lines hit "$scratch/c3-moved.trace")" 2 hit "$scratch/c3-moved.trace"
echo "case 3: source edit rebuilt libclang_rt.asan.a once, kept the static archive hit and moved install hit"

# 4. A four-process race on a cold cache builds the Darwin dylib once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target aarch64-macos -O0 -fsanitize=address "$programs/asan.c" \
            -o "$out/race$index" 2>"$scratch/race$index.trace"
        echo "$?" >"$scratch/race$index.status"
    ) &
done
wait
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-asan: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(family_lines build "$scratch/race$index.trace")))
    hits=$((hits + $(family_lines hit "$scratch/race$index.trace")))
done
if [ "$builds" -ne 1 ] || [ "$hits" -ne 3 ]; then
    echo "cache-asan: four race links had $builds builds and $hits hits, expected 1 and 3" >&2
    exit 1
fi
echo "case 4: four race links built the Darwin dylib once"

# 5. Commands that never link a sanitizer succeed without creating the cache.
check_lazy_commands aarch64-linux-musl "$hello_source"
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# An unwritable cache root fails a real sanitizer link with a full diagnostic.
rm -f "$unwritable"
: >"$unwritable"
unwritable_out=$scratch/unwritable-out
rm -rf "$unwritable_out"
mkdir -p "$unwritable_out"
if TONIC_GLOBAL_CACHE_DIR=$unwritable "$tonic" cc -target aarch64-macos -fsanitize=address "$programs/asan.c" \
    -o "$unwritable_out/asan" >"$unwritable_out/stdout" 2>"$unwritable_stderr"; then
    echo "cache-asan: sanitizer link with unwritable cache root succeeded" >&2
    exit 1
fi
for needed in "$unwritable" TONIC_GLOBAL_CACHE_DIR aarch64-macos ": failed to build lib"; do
    if ! grep -F -q "$needed" "$unwritable_stderr"; then
        echo "cache-asan: unwritable cache error missing '$needed':" >&2
        cat "$unwritable_stderr" >&2
        exit 1
    fi
done
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 6. Other families still resolve; the existing sanitizer suite passes through the cache.
case7_cache=$scratch/case7-cache
TONIC_GLOBAL_CACHE_DIR=$case7_cache "$tonic" cc -target aarch64-macos -O2 "$programs/hello.c" -o "$out/case7-hello"
TONIC_GLOBAL_CACHE_DIR=$case7_cache "$tonic" c++ -target aarch64-macos -O2 "$programs/cxx.cpp" -o "$out/case7-cxx"
for target in $targets; do
    dir=$(piece_dir "$target")
    for file in $(pieces_for "$target"); do
        cp "$reference/$dir/$file" "$install/lib/$dir/$file"
    done
done
TONIC_GLOBAL_CACHE_DIR=$scratch/asan-suite-cache sh "$repo/tests/asan.sh" "$tonic" "$scratch/asan-suite"
echo "case 7: other families resolved and tests/asan.sh passed with the cached runtime"

# 7. Shell syntax and optional cache and piece-runner suites.
sh -n "$here/cache-asan.sh" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: bootstrap and stage-pieces syntax ok"
echo "cache-asan: PASS"
