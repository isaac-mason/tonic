#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

always_count=20
import_lib_names=""
for lib in api-ms-win-crt-conio-l1-1-0 api-ms-win-crt-convert-l1-1-0 \
    api-ms-win-crt-environment-l1-1-0 api-ms-win-crt-filesystem-l1-1-0 \
    api-ms-win-crt-heap-l1-1-0 api-ms-win-crt-locale-l1-1-0 \
    api-ms-win-crt-math-l1-1-0 api-ms-win-crt-multibyte-l1-1-0 \
    api-ms-win-crt-private-l1-1-0 api-ms-win-crt-process-l1-1-0 \
    api-ms-win-crt-runtime-l1-1-0 api-ms-win-crt-stdio-l1-1-0 \
    api-ms-win-crt-string-l1-1-0 api-ms-win-crt-time-l1-1-0 \
    api-ms-win-crt-utility-l1-1-0 advapi32 kernel32 ntdll shell32 user32 \
    pathcch api-ms-win-core-path-l1-1-0 \
    api-ms-win-core-winrt-l1-1-0 api-ms-win-core-winrt-error-l1-1-0 \
    api-ms-win-core-winrt-error-l1-1-1 api-ms-win-core-winrt-registration-l1-1-0 \
    api-ms-win-core-winrt-robuffer-l1-1-0 api-ms-win-core-winrt-roparameterizediid-l1-1-0 \
    api-ms-win-core-winrt-string-l1-1-0 api-ms-win-ro-typeresolution-l1-1-0; do
    import_lib_names="$import_lib_names $lib.lib"
done

check_oracle() {
    python3 - "$1" "$2" "$3" "$4" "$5" "$6" "$7" "$8" "$scratch" <<'PY'
import os
import subprocess
import sys

target, machine, cache, install, tonic, llvm_bin, expected_dirs, expected_files, scratch = sys.argv[1:10]
libs_root = os.path.join(install, "libc", "mingw")
dlltool = os.path.join(llvm_bin, "llvm-dlltool")
if not os.path.exists(dlltool):
    print("oracle skipped: no llvm-dlltool")
    sys.exit(0)

merged = {}
with open(os.path.join(libs_root, "merged-import-libs.txt")) as handle:
    for line in handle:
        words = line.split()
        if words:
            merged[words[0]] = words[1:]

def find_def(part):
    for sub in ("libarm64", "lib64", "lib-common"):
        for ext in (".def", ".def.in"):
            path = os.path.join(libs_root, sub, part + ext)
            if os.path.exists(path):
                return path
    raise AssertionError("no definition for " + part)

out_root = os.path.join(cache, "o")
dirs = []
for directory in sorted(os.listdir(out_root)):
    path = os.path.join(out_root, directory)
    if not os.path.isdir(path):
        continue
    if any(name.endswith(".lib") for name in os.listdir(path)):
        dirs.append(directory)
if len(dirs) != int(expected_dirs):
    raise AssertionError("cache has %d entry directories, expected %s" % (len(dirs), expected_dirs))
total_files = 0
checked = 0
aliases = 0
work = os.path.join(scratch, "oracle-" + target)
os.makedirs(work, exist_ok=True)
for directory in dirs:
    directory_path = os.path.join(out_root, directory)
    files = sorted(os.listdir(directory_path))
    for name in files:
        if not name.endswith(".lib"):
            raise AssertionError("unexpected cache output " + name)
        total_files += 1
        part = name[:-4]
        data = open(os.path.join(directory_path, name), "rb").read()
        if part in merged and len(merged[part]) == 1 and merged[part][0] != part:
            alias = os.path.join(directory_path, merged[part][0] + ".lib")
            if not os.path.exists(alias):
                raise AssertionError("alias %s has no %s" % (name, merged[part][0] + ".lib"))
            if open(alias, "rb").read() != data:
                raise AssertionError("alias %s differs from its part" % name)
            aliases += 1
            continue
        definition = find_def(part)
        if definition.endswith(".def.in"):
            preprocessed = os.path.join(work, part + ".def")
            subprocess.run([tonic, "cc", "-target", target, "-w", "-E", "-P", "-x", "c",
                            "-I", os.path.join(libs_root, "def-include"), definition, "-o", preprocessed],
                           check=True)
            definition = preprocessed
        reference = os.path.join(work, part + ".ref.lib")
        subprocess.run([dlltool, "-m", machine, "-d", definition, "-l", reference], check=True)
        if open(reference, "rb").read() != data:
            raise AssertionError("%s differs from the llvm-dlltool reference" % name)
        checked += 1
if total_files != int(expected_files):
    raise AssertionError("cache has %d .lib files, expected %s" % (total_files, expected_files))
print("%s: %d entry directories, %d files (%d matched llvm-dlltool, %d alias)" %
      (target, len(dirs), total_files, checked, aliases))
PY
}

# 1. Cold build, then a warm hit with identical bytes.
cache1=$scratch/cache1
hello1=$out/hello1.exe
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello1" 2>"$scratch/first.trace"
expect_count "first link builds" "$(count_builds_of "$scratch/first.trace" $import_lib_names)" "$always_count" build "$scratch/first.trace"
expect_count "first link hits" "$(count_hits_of "$scratch/first.trace" $import_lib_names)" 0 hit "$scratch/first.trace"
first_hash=$(digest "$hello1")
TONIC_GLOBAL_CACHE_DIR=$cache1 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello1" 2>"$scratch/second.trace"
expect_count "second link builds" "$(count_builds_of "$scratch/second.trace" $import_lib_names)" 0 build "$scratch/second.trace"
expect_count "second link hits" "$(count_hits_of "$scratch/second.trace" $import_lib_names)" "$always_count" hit "$scratch/second.trace"
if [ "$(digest "$hello1")" != "$first_hash" ]; then
    echo "cache-mingw-imports: warm link changed the program bytes" >&2
    exit 1
fi
python3 - "$cache1" <<'PY'
import os
import sys
cache = sys.argv[1]
expected = [
    "api-ms-win-crt-conio-l1-1-0", "api-ms-win-crt-convert-l1-1-0",
    "api-ms-win-crt-environment-l1-1-0", "api-ms-win-crt-filesystem-l1-1-0",
    "api-ms-win-crt-heap-l1-1-0", "api-ms-win-crt-locale-l1-1-0",
    "api-ms-win-crt-math-l1-1-0", "api-ms-win-crt-multibyte-l1-1-0",
    "api-ms-win-crt-private-l1-1-0", "api-ms-win-crt-process-l1-1-0",
    "api-ms-win-crt-runtime-l1-1-0", "api-ms-win-crt-stdio-l1-1-0",
    "api-ms-win-crt-string-l1-1-0", "api-ms-win-crt-time-l1-1-0",
    "api-ms-win-crt-utility-l1-1-0", "advapi32", "kernel32", "ntdll", "shell32", "user32",
]
out = os.path.join(cache, "o")
dirs = []
for directory in sorted(os.listdir(out)):
    path = os.path.join(out, directory)
    if os.path.isdir(path) and any(name.endswith(".lib") for name in os.listdir(path)):
        dirs.append(directory)
if len(dirs) != len(expected):
    raise AssertionError("cache has %d import entry directories, expected %d" % (len(dirs), len(expected)))
names = []
for directory in dirs:
    files = sorted(os.listdir(os.path.join(out, directory)))
    if len(files) != 1:
        raise AssertionError("entry %s has %d outputs" % (directory, len(files)))
    names.append(files[0][:-4])
if sorted(names) != sorted(expected):
    raise AssertionError("cached libraries differ from the always-linked set")
PY
echo "case 1: cold build $always_count, warm hit 0 builds, identical program bytes, one entry per library"

# 2. Every request on both machines, aliases, multi-output entries and the oracle.
cache2x=$scratch/cache2x
cache2arm=$scratch/cache2arm
hello2x=$out/hello2-x86_64.exe
hello2arm=$out/hello2-aarch64.exe
TONIC_GLOBAL_CACHE_DIR=$cache2x TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -lpathcch -lruntimeobject -o "$hello2x" \
    2>"$scratch/c2x.trace"
expect_count "case 2 x86_64 builds" "$(count_builds_of "$scratch/c2x.trace" $import_lib_names)" 22 build "$scratch/c2x.trace"
expect_count "case 2 x86_64 hits" "$(count_hits_of "$scratch/c2x.trace" $import_lib_names)" 0 hit "$scratch/c2x.trace"
TONIC_GLOBAL_CACHE_DIR=$cache2arm TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target aarch64-windows-gnu "$hello_source" -lpathcch -lruntimeobject -o "$hello2arm" \
    2>"$scratch/c2arm.trace"
expect_count "case 2 aarch64 builds" "$(count_builds_of "$scratch/c2arm.trace" $import_lib_names)" 22 build "$scratch/c2arm.trace"
expect_count "case 2 aarch64 hits" "$(count_hits_of "$scratch/c2arm.trace" $import_lib_names)" 0 hit "$scratch/c2arm.trace"
check_oracle x86_64-windows-gnu "i386:x86-64" "$cache2x" "$install/lib" "$tonic" "$llvm_bin" 22 30
check_oracle aarch64-windows-gnu "arm64" "$cache2arm" "$install/lib" "$tonic" "$llvm_bin" 22 30
TONIC_GLOBAL_CACHE_DIR=$cache2x TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target aarch64-windows-gnu "$hello_source" -lpathcch -lruntimeobject \
    -o "$out/hello2-arm-in-x.exe" 2>"$scratch/c2x-arm.trace"
expect_count "case 2 aarch64 in x86_64 cache builds" "$(count_builds_of "$scratch/c2x-arm.trace" $import_lib_names)" 22 build "$scratch/c2x-arm.trace"
expect_count "case 2 aarch64 in x86_64 cache hits" "$(count_hits_of "$scratch/c2x-arm.trace" $import_lib_names)" 0 hit "$scratch/c2x-arm.trace"
TONIC_GLOBAL_CACHE_DIR=$cache2x TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target aarch64-windows-gnu "$hello_source" -lpathcch -lruntimeobject \
    -o "$out/hello2-arm-in-x-again.exe" 2>"$scratch/c2x-arm-again.trace"
expect_count "case 2 aarch64 relink builds" "$(count_builds_of "$scratch/c2x-arm-again.trace" $import_lib_names)" 0 build "$scratch/c2x-arm-again.trace"
expect_count "case 2 aarch64 relink hits" "$(count_hits_of "$scratch/c2x-arm-again.trace" $import_lib_names)" 22 hit "$scratch/c2x-arm-again.trace"
echo "case 2: both machines linked, aliases and multi-output entries matched the oracle"

# 3. Editing one staged input rebuilds exactly the affected piece once; a moved install hits.
cache3=$scratch/cache3
hello3=$out/hello3.exe
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello3" 2>"$scratch/c3-first.trace"
expect_count "case 3 first link builds" "$(count_builds_of "$scratch/c3-first.trace" $import_lib_names)" "$always_count" build "$scratch/c3-first.trace"
printf '\n; cache-mingw-imports change\n' >>"$install/lib/libc/mingw/lib-common/shell32.def"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello3" 2>"$scratch/c3-def.trace"
expect_count "case 3 def edit builds" "$(count_builds_of "$scratch/c3-def.trace" $import_lib_names)" 1 build "$scratch/c3-def.trace"
expect_count "case 3 def edit hits" "$(count_hits_of "$scratch/c3-def.trace" $import_lib_names)" 19 hit "$scratch/c3-def.trace"
def_build_dir=$(awk '$2 == "build" {print $3}' "$scratch/c3-def.trace")
if [ ! -f "$def_build_dir/shell32.lib" ]; then
    echo "cache-mingw-imports: def edit rebuilt an entry without shell32.lib: $def_build_dir" >&2
    exit 1
fi
printf '\n// cache-mingw-imports change\n' >>"$install/lib/libc/mingw/lib-common/api-ms-win-crt-convert-l1-1-0.def.in"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$hello3" 2>"$scratch/c3-defin.trace"
expect_count "case 3 def.in edit builds" "$(count_builds_of "$scratch/c3-defin.trace" $import_lib_names)" 1 build "$scratch/c3-defin.trace"
expect_count "case 3 def.in edit hits" "$(count_hits_of "$scratch/c3-defin.trace" $import_lib_names)" 19 hit "$scratch/c3-defin.trace"
defin_build_dir=$(awk '$2 == "build" {print $3}' "$scratch/c3-defin.trace")
if [ ! -f "$defin_build_dir/api-ms-win-crt-convert-l1-1-0.lib" ]; then
    echo "cache-mingw-imports: def.in edit rebuilt an entry without its library: $defin_build_dir" >&2
    exit 1
fi
edit_hash=$(digest "$hello3")
moved=$scratch/moved
cp -R "$install" "$moved"
TONIC_GLOBAL_CACHE_DIR=$cache3 TONIC_CACHE_TRACE=1 \
    "$moved/tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$out/hello3-moved.exe" \
    2>"$scratch/c3-moved.trace"
expect_count "case 3 moved link builds" "$(count_builds_of "$scratch/c3-moved.trace" $import_lib_names)" 0 build "$scratch/c3-moved.trace"
expect_count "case 3 moved link hits" "$(count_hits_of "$scratch/c3-moved.trace" $import_lib_names)" "$always_count" hit "$scratch/c3-moved.trace"
if [ "$(digest "$out/hello3-moved.exe")" != "$edit_hash" ]; then
    echo "cache-mingw-imports: moved install changed the program bytes" >&2
    exit 1
fi
echo "case 3: def and def.in edits each rebuilt one entry, moved install hit"

# 4. A four-process race on a cold cache builds each library once.
cache4=$scratch/cache4
for index in 1 2 3 4; do
    (
        if TONIC_GLOBAL_CACHE_DIR=$cache4 TONIC_CACHE_TRACE=1 \
            "$tonic" cc -target x86_64-windows-gnu "$hello_source" -o "$out/race$index.exe" \
            2>"$scratch/race$index.trace"; then
            echo 0 >"$scratch/race$index.status"
        else
            echo $? >"$scratch/race$index.status"
        fi
    ) &
done
wait
for index in 1 2 3 4; do
    status=$(cat "$scratch/race$index.status")
    if [ "$status" -ne 0 ]; then
        echo "cache-mingw-imports: race link $index exited $status" >&2
        cat "$scratch/race$index.trace" >&2
        exit 1
    fi
    if [ "$(digest "$out/race$index.exe")" != "$first_hash" ]; then
        echo "cache-mingw-imports: race link $index bytes differ" >&2
        exit 1
    fi
done
builds=0
hits=0
for index in 1 2 3 4; do
    builds=$((builds + $(count_builds_of "$scratch/race$index.trace" $import_lib_names)))
    hits=$((hits + $(count_hits_of "$scratch/race$index.trace" $import_lib_names)))
done
if [ "$builds" -ne "$always_count" ] || [ "$hits" -ne $((always_count * 3)) ]; then
    echo "cache-mingw-imports: race had $builds builds and $hits hits, expected $always_count and $((always_count * 3))" >&2
    exit 1
fi
echo "case 4: four race links built $builds entries once and hit $hits times"

# 5. Commands that never link succeed with an unusable cache root.
check_lazy_commands x86_64-linux-musl "$hello_source"
lazy_bad=/nonexistent/x
lazy_windows=$scratch/lazy-windows
mkdir -p "$lazy_windows"
TONIC_GLOBAL_CACHE_DIR=$lazy_bad "$tonic" --version >/dev/null
TONIC_GLOBAL_CACHE_DIR=$lazy_bad "$tonic" cc -target x86_64-windows-gnu -### "$hello_source" >/dev/null 2>"$lazy_windows/hash.txt"
TONIC_GLOBAL_CACHE_DIR=$lazy_bad "$tonic" cc -target x86_64-windows-gnu -E "$hello_source" -o "$lazy_windows/hello.i"
TONIC_GLOBAL_CACHE_DIR=$lazy_bad "$tonic" cc -target x86_64-windows-gnu -S "$hello_source" -o "$lazy_windows/hello.s"
TONIC_GLOBAL_CACHE_DIR=$lazy_bad "$tonic" cc -target x86_64-windows-gnu -c "$hello_source" -o "$lazy_windows/hello.o"
if [ -e "$lazy_bad" ]; then
    echo "cache-mingw-imports: cache path $lazy_bad was created" >&2
    exit 1
fi
echo "case 5: --version, -###, -E, -S, -c and -r succeeded without creating the cache"

# 6. An unwritable cache root fails a real link with a full diagnostic.
check_unwritable_cache ": failed to build lib" x86_64-windows-gnu "$hello_source"
echo "case 6: unwritable cache diagnostic: $(cat "$unwritable_stderr")"

# 7. Other families' links still succeed alongside the cached import libraries.
case7_cache=$scratch/case7-cache
mkdir -p "$case7_cache"
out7=$scratch/out7
mkdir -p "$out7"
(
    cd "$out7"
    TONIC_GLOBAL_CACHE_DIR=$case7_cache "$tonic" cc -target aarch64-linux-musl -O2 "$programs/hello.c" -o hello-aarch64
    TONIC_GLOBAL_CACHE_DIR=$case7_cache "$tonic" cc -target aarch64-linux-musl -O2 "$programs/threads.c" -o threads-aarch64
)
echo "case 7: aarch64 musl hello and threads links succeeded"

# 8. Shell syntax and optional cache and piece-runner suites.
sh -n "$here/cache-mingw-imports.sh" "$repo/bootstrap" "$repo/tools/stage-pieces.sh" "$here/cache-common.sh"
if [ -n "${TONIC_CACHE_TEST:-}" ]; then
    python3 -B "$here/cache.py" "$TONIC_CACHE_TEST"
fi
if [ -n "${TONIC_PIECE_RUNNER:-}" ]; then
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER"
    python3 -B "$here/pieces.py" "$TONIC_PIECE_RUNNER" --tonic "$tonic"
fi
echo "case 8: bootstrap and stage-pieces syntax ok"
echo "cache-mingw-imports: PASS"
