#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
script=$root/.github/scripts/control.sh
tmp=$(mktemp -d "${TMPDIR:-/tmp}/control-test.XXXXXXXX")
tmp=$(cd "$tmp" && pwd)
trap 'rm -rf "$tmp"' EXIT

fail() {
    echo "control tests: $*" >&2
    exit 1
}

# Disabled mode is a no-op in both modes.
for mode in relink compare; do
    d=$tmp/disabled-$mode
    mkdir -p "$d/repo/.github/scripts" "$d/bin"
    cp "$script" "$d/repo/.github/scripts/control.sh"
    cat > "$d/bin/cmake" <<'EOF'
#!/bin/sh
echo invoked >> "$LOG"
exit 1
EOF
    chmod +x "$d/bin/cmake"
    status=0
    PATH="$d/bin:$PATH" LOG="$d/log" sh "$d/repo/.github/scripts/control.sh" "$mode" false not-a-target "" \
        > "$d/out" 2> "$d/err" || status=$?
    [ $status -eq 0 ] || fail "disabled $mode exited $status"
    [ ! -e "$d/log" ] || fail "disabled $mode ran cmake"
done

write_cmake() {
    cat > "$1/bin/cmake" <<'EOF'
#!/bin/sh
set -eu
printf 'cmake %s\n' "$*" >> "$LOG"
case ${1:-} in
    -E)
        [ "${2:-}" = sha256sum ] || exit 2
        shift 2
        for f in "$@"; do
            if command -v sha256sum > /dev/null 2>&1; then
                h=$(sha256sum < "$f" | cut -d' ' -f1)
            else
                h=$(shasum -a 256 < "$f" | cut -d' ' -f1)
            fi
            printf '%s  %s\n' "$h" "$f"
        done
        ;;
    -S)
        build=
        flags=
        shift
        [ $# -ge 1 ] || exit 2
        shift
        while [ $# -gt 0 ]; do
            case $1 in
                -B) build=$2; shift 2 ;;
                -DCMAKE_EXE_LINKER_FLAGS=*) flags=${1#-DCMAKE_EXE_LINKER_FLAGS=}; shift ;;
                *) exit 2 ;;
            esac
        done
        new=$build/CMakeCache.txt.new
        sed "s|^CMAKE_EXE_LINKER_FLAGS:STRING=.*|CMAKE_EXE_LINKER_FLAGS:STRING=$flags|" "$build/CMakeCache.txt" > "$new"
        mv "$new" "$build/CMakeCache.txt"
        ;;
    --build)
        shift
        build=$1
        if [ "${STUB_DRIFT:-0}" = 1 ]; then
            set -- "$build"/CMakeFiles/tonic.dir/src/*.cpp.*
            printf 'drift\n' >> "$1"
        fi
        ;;
    *) exit 2 ;;
esac
EOF
    chmod +x "$1/bin/cmake"
}

write_compiler_shims() {
    for tool in clang clang++ cc c++ gcc arch tonic; do
        cat > "$1/bin/$tool" <<'EOF'
#!/bin/sh
printf 'compiler %s\n' "$0" >> "$LOG"
exit 1
EOF
        chmod +x "$1/bin/$tool"
    done
}

prepare_relink() {
    d=$1
    target=$2
    suffix=$3
    name=tonic$suffix
    obj=o
    case $target in *windows*) obj=obj ;; esac
    release_flags=-Wl,--gc-sections,--strip-all,--thinlto-jobs=4
    case $target in *-macos) release_flags=-Wl,-dead_strip,-S,-x,--thinlto-jobs=4 ;; esac
    mkdir -p "$d/repo/.github/scripts" "$d/bin" \
        "$d/build/cross/$target/out" \
        "$d/build/cross/$target/tonic-build/CMakeFiles/tonic.dir/src"
    cp "$script" "$d/repo/.github/scripts/control.sh"
    write_cmake "$d"
    write_compiler_shims "$d"
    printf 'release-%s\n' "$target" > "$d/build/cross/$target/out/$name"
    cp "$d/build/cross/$target/out/$name" "$d/build/cross/$target/tonic-build/$name"
    printf 'object-a\n' > "$d/build/cross/$target/tonic-build/CMakeFiles/tonic.dir/src/a.cpp.$obj"
    printf 'object-b\n' > "$d/build/cross/$target/tonic-build/CMakeFiles/tonic.dir/src/b.cpp.$obj"
    printf 'CMAKE_EXE_LINKER_FLAGS:STRING=%s\n' "$release_flags" \
        > "$d/build/cross/$target/tonic-build/CMakeCache.txt"
}

run_relink() {
    d=$1
    target=$2
    suffix=$3
    shift 3
    LOG=$d/log TONIC_BUILD=$d/build PATH="$d/bin:$PATH" \
        sh "$d/repo/.github/scripts/control.sh" relink true "$target" "$suffix" "$@"
}

# Cross-built x86_64-macos relink removes strip flags, keeps ThinLTO jobs,
# hashes objects unchanged, and never runs a compiler on the ARM host.
d=$tmp/relink-xm
prepare_relink "$d" x86_64-macos ""
status=0
run_relink "$d" x86_64-macos "" --out "$d/control.tar" > "$d/out" 2> "$d/err" || status=$?
if [ $status -ne 0 ]; then
    cat "$d/out" "$d/err" >&2
    fail "x86_64-macos relink exited $status"
fi
[ "$(tar -tf "$d/control.tar" | tr -d '\r')" = tonic ] || fail "unexpected x86_64-macos control archive"
[ "$(sed -n 's/^CMAKE_EXE_LINKER_FLAGS:STRING=//p' "$d/build/cross/x86_64-macos/tonic-build/CMakeCache.txt")" = "-Wl,--thinlto-jobs=4" ] \
    || fail "strip flags were not removed"
if grep -q '^compiler ' "$d/log"; then
    fail "x86_64-macos relink ran a compiler or arch"
fi
grep -q -- '-DCMAKE_EXE_LINKER_FLAGS=-Wl,--thinlto-jobs=4' "$d/log" || fail "control flags not passed to cmake"

# The target and its executable suffix are explicit, not derived from the host.
d=$tmp/relink-win
prepare_relink "$d" aarch64-windows-gnu .exe
status=0
run_relink "$d" aarch64-windows-gnu .exe --out "$d/control.tar" > "$d/out" 2> "$d/err" || status=$?
if [ $status -ne 0 ]; then
    cat "$d/out" "$d/err" >&2
    fail "aarch64-windows-gnu relink exited $status"
fi
[ "$(tar -tf "$d/control.tar" | tr -d '\r')" = tonic.exe ] || fail "unexpected Windows control archive"
if grep -q '^compiler ' "$d/log"; then
    fail "Windows cross relink ran a compiler"
fi

# Object drift is rejected.
d=$tmp/relink-drift
prepare_relink "$d" aarch64-macos ""
status=0
STUB_DRIFT=1 run_relink "$d" aarch64-macos "" --out "$d/control.tar" > "$d/out" 2> "$d/err" || status=$?
[ $status -ne 0 ] || fail "object drift was accepted"
grep -q 'object hashes changed' "$d/err" || fail "object drift error missing"

# Wrong target or mismatched suffix is rejected before anything runs.
d=$tmp/relink-wrong
prepare_relink "$d" aarch64-macos ""
status=0
run_relink "$d" no-such-target "" --out "$d/control.tar" > "$d/out" 2> "$d/err" || status=$?
[ $status -ne 0 ] || fail "unsupported target was accepted"
[ ! -e "$d/log" ] || fail "unsupported target invoked cmake"
status=0
run_relink "$d" aarch64-macos .exe --out "$d/control.tar" > "$d/out" 2> "$d/err" || status=$?
[ $status -ne 0 ] || fail "mismatched executable suffix was accepted"
[ ! -e "$d/log" ] || fail "mismatched executable suffix invoked cmake"

# Expected native target for compare fixtures.
case "$(uname -s):$(uname -m)" in
    Darwin:arm64) good=aarch64-macos; bad=x86_64-macos ;;
    Darwin:x86_64) good=x86_64-macos; bad=aarch64-macos ;;
    Linux:aarch64) good=aarch64-linux-musl; bad=x86_64-linux-musl ;;
    Linux:x86_64) good=x86_64-linux-musl; bad=aarch64-linux-musl ;;
    *) fail "unsupported test host" ;;
esac

prepare_compare() {
    d=$1
    target=$2
    suffix=$3
    name=tonic$suffix
    mkdir -p "$d/repo/.github/scripts" "$d/repo/tests" "$d/release/lib" "$d/control-src" "$d/bin"
    cp "$script" "$d/repo/.github/scripts/control.sh"
    printf 'release-executable\n' > "$d/release/$name"
    printf 'lib-marker\n' > "$d/release/lib/marker"
    printf 'control-executable\n' > "$d/control-src/$name"
    tar -cf "$d/control.tar" -C "$d/control-src" "$name"
    cat > "$d/repo/tests/programs.sh" <<'EOF'
#!/bin/sh
set -eu
printf 'programs %s\n' "$1" >> "$LOG"
[ -e "$(dirname "$1")/first" ] || ln "$1" "$(dirname "$1")/first"
[ -f "$(dirname "$1")/lib/marker" ] || { echo "missing shared lib" >&2; exit 1; }
count=60
if [ "${STUB_COUNT_MISMATCH:-0}" = 1 ]; then count=59; fi
i=0
while [ $i -lt $count ]; do
    digest=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
    if [ "${STUB_DIGEST_DIFF:-0}" = 1 ] && [ $i -eq 0 ] && grep -q release "$1"; then
        digest=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
    fi
    printf 'fixture hello %s\n' "$digest"
    i=$((i + 1))
done
EOF
    cat > "$d/repo/tests/ubsan.sh" <<'EOF'
#!/bin/sh
set -eu
printf 'ubsan %s\n' "$1" >> "$LOG"
[ -f "$(dirname "$1")/lib/marker" ] || { echo "missing shared lib" >&2; exit 1; }
count=${STUB_UBSAN_COUNT:-18}
i=0
while [ $i -lt "$count" ]; do
    printf 'fixture c passed bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n'
    i=$((i + 1))
done
EOF
    chmod +x "$d/repo/tests/programs.sh" "$d/repo/tests/ubsan.sh"
}

run_compare() {
    d=$1
    target=$2
    suffix=$3
    shift 3
    LOG=$d/log PATH="$d/bin:$PATH" \
        sh "$d/repo/.github/scripts/control.sh" compare true "$target" "$suffix" \
        --release "$d/release" --control "$d/control.tar" --scratch "$d/scratch" "$@"
}

# Healthy compare shares one scratch path and the installed release lib.
d=$tmp/compare-ok
prepare_compare "$d" "$good" ""
status=0
run_compare "$d" "$good" "" > "$d/out" 2> "$d/err" || status=$?
if [ $status -ne 0 ]; then
    cat "$d/out" "$d/err" >&2
    fail "healthy compare exited $status"
fi
grep -q 'programs 60 identical digests' "$d/out" || fail "missing programs count"
grep -q 'ubsan 18 identical digests' "$d/out" || fail "missing ubsan count"
[ -f "$d/scratch/lib/marker" ] || fail "release lib was not copied to scratch"
[ "$(cat "$d/scratch/first")" = control-executable ] || fail "the release overwrote an executable that had run"
[ "$(grep '^programs ' "$d/log" | sort -u)" = "programs $d/scratch/tonic" ] || fail "runs did not share one scratch executable"
[ "$(grep -c '^programs ' "$d/log" || true)" = 2 ] || fail "programs suite did not run twice"
[ "$(grep -c '^ubsan ' "$d/log" || true)" = 2 ] || fail "ubsan suite did not run twice"

# A differing digest is rejected.
d=$tmp/compare-digest
prepare_compare "$d" "$good" ""
status=0
STUB_DIGEST_DIFF=1 run_compare "$d" "$good" "" > "$d/out" 2> "$d/err" || status=$?
[ $status -ne 0 ] || fail "digest mismatch was accepted"

# A short programs or UBSan output is rejected.
d=$tmp/compare-programs-count
prepare_compare "$d" "$good" ""
status=0
STUB_COUNT_MISMATCH=1 run_compare "$d" "$good" "" > "$d/out" 2> "$d/err" || status=$?
[ $status -ne 0 ] || fail "programs count mismatch was accepted"

d=$tmp/compare-ubsan-count
prepare_compare "$d" "$good" ""
status=0
STUB_UBSAN_COUNT=17 run_compare "$d" "$good" "" > "$d/out" 2> "$d/err" || status=$?
[ $status -ne 0 ] || fail "ubsan count mismatch was accepted"

# A target that does not match the native host is rejected before suites run.
d=$tmp/compare-wrong-target
prepare_compare "$d" "$good" ""
status=0
run_compare "$d" "$bad" "" > "$d/out" 2> "$d/err" || status=$?
[ $status -ne 0 ] || fail "wrong native target was accepted"
[ ! -e "$d/log" ] || fail "wrong native target ran suites"

echo "control tests: ok"
