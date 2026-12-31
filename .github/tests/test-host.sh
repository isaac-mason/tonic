#!/usr/bin/env bash
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/tonic-test-host.XXXXXX")
tmp=$(cd "$tmp" && pwd)
trap 'rm -rf "$tmp"' EXIT
stub=$tmp/repo
mkdir -p "$stub/.github/scripts" "$stub/tests/bar" "$stub/tests/real" "$stub/tests/upstream" "$stub/bin"
stub=$(cd "$stub" && pwd)
cp "$repo/.github/scripts/test-host.sh" "$stub/.github/scripts/test-host.sh"
chmod +x "$stub/.github/scripts/test-host.sh"
cp "$repo/tests/host.sh" "$repo/tests/rows.sh" "$stub/tests/"
: > "$stub/tonic"
chmod +x "$stub/tonic"
printf 'archive\n' > "$stub/archive.tar"
printf 'control\n' > "$stub/control.tar"

scripts=
write_stub() {
    local path=$1
    mkdir -p "$(dirname "$stub/$path")"
    {
        case $path in
        *.py)
            echo "import os, sys"
            echo "print('$path', file=open(os.environ['SCRIPT_LOG'], 'a'))"
            echo "if os.environ.get('SCRIPT_FAIL') == '$path': sys.exit(1)"
            ;;
        *)
            echo "#!/bin/sh"
            echo "echo '$path' >> \"\$SCRIPT_LOG\""
            echo "[ \"\${SCRIPT_FAIL:-}\" != '$path' ] || exit 1"
            ;;
        esac
        cat
    } > "$stub/$path"
    chmod +x "$stub/$path"
    scripts="$scripts $path"
}

write_stub bin/sudo <<'EOF'
echo "install $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != install ] || exit 1
EOF

cat > "$stub/bin/msys2" <<'EOF'
#!/bin/sh
exec env -i PATH="$PATH" HOME="$HOME" MSYSTEM="$MSYSTEM" TEST_LOG="$TEST_LOG" SCRIPT_LOG="$SCRIPT_LOG" bash "$@"
EOF
chmod +x "$stub/bin/msys2"

write_stub tests/version.sh <<'EOF'
echo "version $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != version ] || exit 1
EOF

write_stub tests/plugin.sh <<'EOF'
echo "plugin $*" >> "$TEST_LOG"
[ -d "$2" ] || { echo "plugin: missing headers $2" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != plugin ] || exit 1
EOF

write_stub tests/bar/update.sh <<'EOF'
echo "update $*" >> "$TEST_LOG"
printf '%s\n' "$*" >> "$UPDATE_LOG"
[ "${CMAKE_GENERATOR:-}" = Ninja ] || { echo "update: CMAKE_GENERATOR is not Ninja" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != update ] || exit 1
EOF

write_stub tests/frontend.sh <<'EOF'
echo "frontend $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != frontend ] || exit 1
EOF
write_stub tests/cmake-ar.sh <<'EOF'
echo "cmake-ar $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != cmake-ar ] || exit 1
EOF

write_stub tests/piece-identity.sh <<'EOF'
echo "cache $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != cache ] || exit 1
EOF
write_stub tests/cache-programs.sh <<'EOF'
echo "cache-programs $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != cache-programs ] || exit 1
EOF
write_stub tests/build-systems/run.sh <<'EOF'
echo "build-systems $*" >> "$TEST_LOG"
echo "${TONIC_HOST:-} ${TONIC_BUILD_SYSTEMS:-} ${TONIC_BUILD_SYSTEMS_REQUIRED:-}" >> "$TEST_LOG.systems"
[ -n "${TONIC_BUILD_SYSTEMS_REQUIRED:-}" ] || { echo "build-systems: nothing is required" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != build-systems ] || exit 1
EOF

write_stub tests/determinism.sh <<'EOF'
echo "determinism $*" >> "$TEST_LOG"
echo determinism-output
[ "${PHASE_FAIL:-}" != determinism ] || exit 1
EOF

write_stub tests/programs.sh <<'EOF'
echo "programs $*" >> "$TEST_LOG"
mkdir -p "$2"
printf 'marker\n' > "$2/marker"
echo program-output
[ "${PHASE_FAIL:-}" != programs ] || exit 1
EOF

write_stub tests/run-programs.sh <<'EOF'
echo "run-programs $*" >> "$TEST_LOG"
[ -f "$1/marker" ] || { echo "run-programs: missing program binaries in $1" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != run-programs ] || exit 1
EOF

write_stub tests/cxx.sh <<'EOF'
echo "cxx $*" >> "$TEST_LOG"
if [ -n "${OWN_LOG:-}" ]; then
    echo "${TONIC_CXX_TARGETS:-} ${TONIC_BUILD_SYSTEMS_TARGETS:-} ${TONIC_ASAN_TARGETS:-} ${TONIC_TSAN_TARGETS:-} ${TONIC_RUNTIMES_TARGETS:-} ${TONIC_REAL_TARGETS:-} ${TONIC_UBSAN_TARGETS:-} ${TONIC_PROGRAMS_TARGETS:-}" >> "$OWN_LOG"
fi
[ "${PHASE_FAIL:-}" != cxx ] || exit 1
EOF

write_stub tests/rc.sh <<'EOF'
echo "rc $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != rc ] || exit 1
EOF

write_stub tests/cache-all.sh <<'EOF'
echo "cache-all $*" >> "$TEST_LOG"
[ "$TONIC_LLVM_SOURCE" = none ] && [ ! -e "$TONIC_COLD_CACHE_DIR" ] && [ "$2" = "$(dirname "$1")/lib" ] || exit 1
echo cache-all-output
[ "${PHASE_FAIL:-}" != cache-all ] || exit 1
EOF

write_stub tests/test_move.py <<'EOF'
print("pieces", file=open(os.environ["TEST_LOG"], "a"))
EOF

write_stub tests/upstream/tools/build.sh <<'EOF'
echo "upstream-driver $*" >> "$TEST_LOG"
mkdir -p "$3/bin"
EOF

write_stub tests/upstream/driver/run.sh <<'EOF'
[ -d "$3" ] || { echo "driver: missing tools in $3" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != upstream-driver ] || exit 1
EOF

write_stub tests/ubsan.sh <<'EOF'
echo "ubsan $*" >> "$TEST_LOG"
echo ubsan-output
[ "${PHASE_FAIL:-}" != ubsan ] || exit 1
EOF

write_stub tests/asan.sh <<'EOF'
echo "asan $*" >> "$TEST_LOG"
echo asan-output
[ "${PHASE_FAIL:-}" != asan ] || exit 1
EOF

write_stub tests/tsan.sh <<'EOF'
echo "tsan $*" >> "$TEST_LOG"
echo tsan-output
[ "${PHASE_FAIL:-}" != tsan ] || exit 1
EOF

write_stub tests/runtimes.sh <<'EOF'
echo "runtimes $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != runtimes ] || exit 1
EOF

write_stub .github/scripts/control.sh <<'EOF'
echo "control $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != control ] || exit 1
EOF

write_stub tests/real/run.sh <<'EOF'
echo "real $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != real ] || exit 1
EOF

write_stub tests/bar/clang.sh <<'EOF'
echo "reference $*" >> "$TEST_LOG"
dir=$3
mkdir -p "$dir"
echo clang-baseline > "$dir/baseline.txt"
echo clang-version > "$dir/version.txt"
echo "$ROOT/fake-clang" > "$dir/path"
[ "${PHASE_FAIL:-}" != reference ] || exit 1
EOF

write_stub tests/upstream/commands.py <<'EOF'
with open(os.environ["TEST_LOG"], "a") as log:
    print("commands", *sys.argv[1:], file=log)
if sys.argv[2:] != [os.environ["ROOT"] + "/fake-clang"]:
    sys.exit("commands: the reference clang is missing")
sys.exit(os.environ.get("PHASE_FAIL") == "commands")
EOF

write_stub tests/bar.sh <<'EOF'
echo "bar $*" >> "$TEST_LOG"
[ "${TONIC_BAR_EARLY_UPDATE:-}" = 1 ] || { echo "bar: TONIC_BAR_EARLY_UPDATE is not 1" >&2; exit 1; }
[ "${TONIC_BAR_REUSE:-}" = 1 ] || { echo "bar: TONIC_BAR_REUSE is not 1" >&2; exit 1; }
[ -n "${CLANG_RUN_ID:-}" ] || { echo "bar: CLANG_RUN_ID is empty" >&2; exit 1; }
[ -n "${TONIC_BAR_HOST:-}" ] || { echo "bar: TONIC_BAR_HOST is empty" >&2; exit 1; }
[ "${CMAKE_GENERATOR:-}" = Ninja ] || { echo "bar: CMAKE_GENERATOR is not Ninja" >&2; exit 1; }
[ -f "$4/programs/marker" ] || { echo "bar: missing program binaries in $4/programs" >&2; exit 1; }
grep -Fq 'program-output' "$5/programs.txt" || { echo "bar: missing program output in $5/programs.txt" >&2; exit 1; }
for suite in ubsan asan tsan; do
    grep -Fq "$suite-output" "$5/$suite.txt" || { echo "bar: missing $suite output in $5/$suite.txt" >&2; exit 1; }
done
[ -s "$3" ] || { echo "bar: missing archive path" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != bar ] || exit 1
EOF

piece_scripts="tests/cache-builtins.sh tests/cache-musl.sh tests/cache-glibc.sh tests/cache-glibc-stubs.sh tests/cache-mingw.sh tests/cache-unwind.sh tests/cache-cxx.sh tests/cache-ubsan.sh tests/cache-asan.sh tests/cache-tsan.sh"
for script in .github/scripts/build-systems.sh tests/link-defaults.sh tests/macos-unwind.sh tests/driver-options.sh tests/library-pairs.sh tests/linker-wrapper.py tests/unicode.py tests/compile-database.py tests/scan-deps.py tests/driver-jobs.sh tests/mingw-libc.sh tests/system.sh \
    tests/libcxx-config.sh tests/glibc-symbols.sh tests/macos-images.py tests/android.py tests/ios.py tests/cmake-checks.sh tests/cmake-macos.py tests/piece-stale.sh tests/piece-rebuild.sh \
    tests/cache-use.sh \
    tests/cache-faults.sh \
    tests/small-disk.sh $piece_scripts; do
    write_stub "$script" < /dev/null
done

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

expect_eq() {
    [ "$1" = "$2" ] || fail "expected [$2], got [$1]: $3"
}

log_phases() {
    awk '{print $1}' "$1" | tr '\n' ' ' | sed 's/ $//'
}

sequence_for() {
    local host=$1 compare=$2 strict=$3 clang_id=$4 out="install version"
    case $host in *-macos) out="$out plugin" ;; esac
    if [ -n "$clang_id" ]; then
        out="$out update frontend cmake-ar cache cache-programs determinism programs run-programs cxx rc build-systems ubsan asan tsan runtimes"
        if [ "$compare" = 1 ]; then out="$out control"; fi
        out="$out real reference commands bar"
    else
        out="$out frontend cmake-ar cache cache-programs determinism programs run-programs cxx rc build-systems ubsan asan tsan runtimes"
        if [ "$compare" = 1 ]; then out="$out control"; fi
        out="$out real"
    fi
    printf '%s' "$out"
}

log_sequence_for() {
    local host=$1 seq
    shift
    seq=$(sequence_for "$host" "$@")
    case $host in
    *-macos) seq=${seq#install } ;;
    esac
    printf '%s' "$seq"
}

case_index=0
start_case() {
    local host=$1 phase_fail=$2 compare=$3 strict=$4 clang_id=$5
    case_index=$((case_index + 1))
    CASE_DIR=$tmp/case-$case_index
    mkdir -p "$CASE_DIR/work"
    : > "$CASE_DIR/log"
    : > "$CASE_DIR/updates"
    : > "$CASE_DIR/scripts"
    export SCRIPT_LOG=$CASE_DIR/scripts
    export SCRIPT_FAIL=
    LOCAL_HEADERS=$CASE_DIR/headers-$host
    mkdir -p "$LOCAL_HEADERS"
    export TONIC_HOST=$host
    export TONIC_EXECUTABLE=$stub/tonic
    export TONIC_ARCHIVE=$stub/archive.tar
    export TONIC_RESULTS=$CASE_DIR/results
    export TONIC_WORK=$CASE_DIR/work
    export TONIC_HEADERS=$LOCAL_HEADERS
    export TONIC_CLANG_RUN_ID=$clang_id
    export TONIC_WINDOWS_CLANG_RUN_ID=456
    export TONIC_CONTROL=$stub/control.tar
    export TONIC_COMPARE_LINK=$compare
    export TONIC_BAR_STRICT_UPDATE=$strict
    export TEST_LOG=$CASE_DIR/log
    export TONIC_STAGE=stage2
    export TONIC_KEEP_GOING=0
    export TONIC_PART=all TONIC_PHASES= TONIC_SCOPE=all
    export PHASE_FAIL=$phase_fail
    export UPDATE_LOG=$CASE_DIR/updates
    export ROOT=$stub
    export PATH=$stub/bin:$PATH
}

execute_case() {
    local status=0
    "$stub/.github/scripts/test-host.sh" pre || status=$?
    if [ "$status" -eq 0 ]; then
        "$stub/.github/scripts/test-host.sh" run || status=$?
    fi
    return "$status"
}

check_durations() {
    python3 - "$1" "$2" <<'PY'
import json
import sys

data = json.load(open(sys.argv[1]))
expected = sys.argv[2].split()
if list(data) != expected:
    raise SystemExit(f"duration phases {list(data)} != {expected}")
for name, seconds in data.items():
    if not isinstance(seconds, int) or isinstance(seconds, bool) or seconds < 0:
        raise SystemExit(f"invalid duration for {name}: {seconds!r}")
PY
}

named_scripts() {
    git -C "$1" grep -hoE '(^|[^A-Za-z0-9_./}-])(\./)?((\.github|tests|tools)/[A-Za-z0-9_./-]+\.(sh|py|ps1)|\./(bootstrap|cross|package|pins|update))' \
        -- .github/workflows .github/actions .github/scripts |
        sed -E 's#^[^A-Za-z0-9_./-]##; s#^\./##' | sort -u
}

check_named_scripts() {
    local script mode result=0
    for script in $(named_scripts "$1"); do
        if ! mode=$(git -C "$1" ls-files --error-unmatch --format='%(objectmode)' -- "$script" 2> /dev/null); then
            echo "$script is not tracked"
            result=1
            continue
        fi
        case $script in
        *.py | *.ps1 | pins | tools/fetch.sh | tools/llvm_source.sh | tools/llvm_tools.sh) ;;
        *) [ "$mode" = 100755 ] || { echo "$script is not executable"; result=1; } ;;
        esac
    done
    return $result
}

check_named_scripts "$repo" || fail "CI names a script that a checkout cannot run"
named=$tmp/named
mkdir -p "$named/.github/workflows" "$named/.github/actions" "$named/.github/scripts" "$named/tests"
git -C "$named" init -q
echo 'run: tests/kept.sh tests/untracked.sh' > "$named/.github/workflows/check.yml"
printf '%s\n' 'check tests/plain.sh' '. ./pins' > "$named/.github/scripts/test-host.sh"
touch "$named/pins" "$named/tests/kept.sh" "$named/tests/untracked.sh" "$named/tests/plain.sh"
git -C "$named" add .github pins tests/kept.sh tests/plain.sh
git -C "$named" update-index --chmod=+x tests/kept.sh
status=0
found=$(check_named_scripts "$named") || status=$?
expect_eq "$status $found" "1 tests/plain.sh is not executable
tests/untracked.sh is not tracked" "scripts that a checkout cannot run"
echo "ok: a checkout has every script that CI names"

grep -Fq 'for guard in 0 1' "$repo/tests/plugin.sh" || fail "tests/plugin.sh lost its two ABI guards"

start_case x86_64-linux "" 1 0 123
status=0
execute_case || status=$?
expect_eq "$status" 0 "Linux ordered run"
expected=$(sequence_for x86_64-linux 1 0 123)
expect_eq "$(log_phases "$CASE_DIR/log")" "$expected" "Linux phase order"
grep -Fq "version $stub/tonic x86_64-linux stage2" "$CASE_DIR/log" || fail "Linux stage2 version argument missing"
expect_eq "$(wc -l < "$CASE_DIR/updates" | tr -d ' ')" 1 "update runs once"
grep -Fq -- '--strict' "$CASE_DIR/updates" && fail "update used --strict while TONIC_BAR_STRICT_UPDATE=0"
grep -Fq "update $stub/tonic $CASE_DIR/results" "$CASE_DIR/log" || fail "update arguments changed"
grep -Fq "control compare true x86_64-linux-musl" "$CASE_DIR/log" || fail "control target mapping"
grep -Fq -- "--release $(dirname "$stub/tonic")" "$CASE_DIR/log" || fail "control release directory"
check_durations "$CASE_DIR/results/durations.json" "$expected"
grep -Fq 'program-output' "$CASE_DIR/results/programs.txt" || fail "program output not saved"
echo "ok: ordered Linux run, stage2 argument, update duration and bar inputs"

start_case x86_64-linux "" 1 1 123
status=0
execute_case || status=$?
expect_eq "$status" 0 "strict update run"
expect_eq "$(wc -l < "$CASE_DIR/updates" | tr -d ' ')" 1 "strict update runs once"
case "$(cat "$CASE_DIR/updates")" in
*" --strict") ;;
*) fail "strict update did not pass --strict" ;;
esac
echo "ok: TONIC_BAR_STRICT_UPDATE=1 passes --strict once"

for host in aarch64-macos x86_64-macos; do
    start_case "$host" "" 1 0 123
    status=0
    execute_case || status=$?
    expect_eq "$status" 0 "$host ordered run"
    expected=$(log_sequence_for "$host" 1 0 123)
    expect_eq "$(log_phases "$CASE_DIR/log")" "$expected" "$host phase order"
    expected=$(sequence_for "$host" 1 0 123)
    grep -Fq "plugin $stub/tonic $LOCAL_HEADERS" "$CASE_DIR/log" || fail "$host plugin headers argument missing"
    grep -Fq "version $stub/tonic $host stage2" "$CASE_DIR/log" || fail "$host stage2 version argument missing"
    expect_eq "$(wc -l < "$CASE_DIR/updates" | tr -d ' ')" 1 "$host update runs once"
    check_durations "$CASE_DIR/results/durations.json" "$expected"
    echo "ok: $host runs both plugin guards against unpacked headers before update"
done

for host in aarch64-windows x86_64-windows; do
    start_case "$host" "" 1 0 123
    export TONIC_MSYS2_BASH=$stub/bin/msys2
    status=0
    execute_case || status=$?
    expect_eq "$status" 0 "$host ordered run"
    systems="cmake meson make cargo cgo"
    expect_eq "$(cat "$CASE_DIR/log.systems")" "$host $systems $systems
$host autotools autotools" "$host build systems in both shells"
    echo "ok: $host builds with autotools in a shell that keeps no variables"
done

start_case x86_64-linux "" 0 0 123
status=0
execute_case || status=$?
expect_eq "$status" 0 "disabled control run"
expected=$(sequence_for x86_64-linux 0 0 123)
expect_eq "$(log_phases "$CASE_DIR/log")" "$expected" "disabled control skipped"
check_durations "$CASE_DIR/results/durations.json" "$expected"
echo "ok: disabled compare-link runs no control workload"

start_case x86_64-linux "" 1 0 123
export TONIC_HEADERS=$tmp/missing-headers
TONIC_HOST=x86_64-macos
export TONIC_HOST
status=0
"$stub/.github/scripts/test-host.sh" pre || status=$?
[ "$status" -ne 0 ] || fail "missing Mac headers did not fail"
expect_eq "$(log_phases "$CASE_DIR/log")" "version" "missing Mac headers stops before plugin"
echo "ok: missing unpacked Mac headers stops before plugin"

for phase in install version plugin update frontend cmake-ar cache cache-programs determinism programs run-programs cxx rc build-systems ubsan asan tsan runtimes control real reference commands bar; do
    host=x86_64-linux
    if [ "$phase" = plugin ]; then host=aarch64-macos; fi
    start_case "$host" "$phase" 1 0 123
    status=0
    execute_case || status=$?
    [ "$status" -ne 0 ] || fail "failing $phase was not propagated"
    expect_eq "$(log_phases "$CASE_DIR/log")" "$(log_sequence_for "$host" 1 0 123 | awk -v p="$phase" '{for(i=1;i<=NF;i++){printf "%s%s", (i>1?" ":""), $i; if($i==p) exit}}')" "failing $phase stops later workload"
    if [ "$phase" = determinism ]; then
        grep -Fq 'determinism-output' "$CASE_DIR/results/determinism.txt" || fail "determinism output not teed"
    fi
    echo "ok: failing $phase fixture stops after $phase"
done

stage1_run=$(sequence_for aarch64-macos 0 0 "" | sed 's/^install version plugin /cache-all /; s/ build-systems / build-systems pieces upstream-driver /')
start_case aarch64-macos "" 0 0 ""
export TONIC_STAGE=stage1 TONIC_KEEP_GOING=1
status=0
execute_case || status=$?
expect_eq "$status" 0 "stage 1 run"
expect_eq "$(log_phases "$CASE_DIR/log")" "version $stage1_run" "stage 1 phase order"
grep -Fq "version $stub/tonic aarch64-macos stage1" "$CASE_DIR/log" || fail "stage 1 version argument missing"
echo "ok: a stage 1 compiler builds its pieces and needs no plugin headers"

for phase in frontend run-programs cache-all upstream-driver real; do
    start_case aarch64-macos "$phase" 0 0 ""
    export TONIC_STAGE=stage1 TONIC_KEEP_GOING=1
    status=0
    execute_case 2> "$CASE_DIR/err" || status=$?
    [ "$status" -ne 0 ] || fail "failing $phase was hidden by TONIC_KEEP_GOING"
    expect_eq "$(log_phases "$CASE_DIR/log")" "version $stage1_run" "failing $phase stopped a later phase"
    grep -Fxq "test-host: failed phases: $phase" "$CASE_DIR/err" || fail "failing $phase was not named"
done
for phase in version plugin; do
    start_case aarch64-macos "$phase" 0 0 ""
    export TONIC_KEEP_GOING=1
    status=0
    execute_case 2> "$CASE_DIR/err" || status=$?
    [ "$status" -ne 0 ] || fail "failing $phase was hidden by TONIC_KEEP_GOING"
    expect_eq "$(log_phases "$CASE_DIR/log")" "$(log_sequence_for aarch64-macos 0 0 "")" "failing $phase stopped a later phase"
    grep -Fxq "test-host: failed phases: $phase" "$CASE_DIR/err" || fail "failing $phase was not named"
done

start_case aarch64-macos update 1 1 123
export TONIC_KEEP_GOING=1 SCRIPT_FAIL=tests/version.sh
status=0
execute_case 2> "$CASE_DIR/err" || status=$?
[ "$status" -ne 0 ] || fail "failing version and update were hidden in a release"
expect_eq "$(log_phases "$CASE_DIR/log")" "$(log_sequence_for aarch64-macos 1 1 123 | sed 's/^version //')" "a failed release phase stopped a later phase"
expect_eq "$(tr '\n' ' ' < "$CASE_DIR/results/failure-stage")" "version update " "failure-stage names the failed phases"
start_case aarch64-macos "" 1 1 123
export TONIC_KEEP_GOING=1
execute_case || fail "a clean release run failed"
[ ! -e "$CASE_DIR/results/failure-stage" ] || fail "a clean run has a failure-stage"
echo "ok: TONIC_KEEP_GOING runs every phase and still fails"

installs_what_it_uses() {
    local installed used
    installed=$(grep -Fxc .github/scripts/build-systems.sh "$SCRIPT_LOG" || true)
    used=$(grep -Fxc tests/build-systems/run.sh "$SCRIPT_LOG" || true)
    expect_eq "$installed" "$((used > 0))" "installs of the build systems for $1"
}

scripts_except() {
    printf '%s\n' $scripts | grep -Fxv -f <(printf '%s\n' "$@") | sort
}

driver_scripts="tests/upstream/tools/build.sh tests/upstream/driver/run.sh"
run_scripts() {
    start_case "$1" "" 1 1 123
    export TONIC_STAGE=$2 TONIC_KEEP_GOING=1 SCRIPT_FAIL=$3
    status=0
    execute_case > /dev/null 2> "$CASE_DIR/err" || status=$?
}

run_scripts aarch64-macos stage2 ""
expect_eq "$status" 0 "stage 2 scripts on a Mac"
expect_eq "$(sort "$SCRIPT_LOG")" "$(scripts_except bin/sudo tests/cache-all.sh tests/test_move.py $piece_scripts $driver_scripts)" "stage 2 scripts on a Mac"
run_scripts x86_64-linux stage1 ""
expect_eq "$status" 0 "stage 1 scripts on Linux"
expect_eq "$(sort "$SCRIPT_LOG")" "$(scripts_except tests/plugin.sh)" "stage 1 scripts on Linux"
run_scripts x86_64-macos stage1 ""
expect_eq "$status" 0 "stage 1 scripts on an Intel Mac"
expect_eq "$(sort "$SCRIPT_LOG")" "$(scripts_except bin/sudo tests/plugin.sh $driver_scripts)" "stage 1 scripts on an Intel Mac"
echo "ok: every script runs once"

for host in aarch64-macos x86_64-macos x86_64-linux aarch64-linux x86_64-windows aarch64-windows; do
    for setup in "stage1 0 " "stage2 1 123"; do
        read -r stage compare clang_id <<< "$setup"
        phases=
        shared=
        if [ "$stage" = stage2 ]; then shared=reference; fi
        parts="all test features"
        case "$stage $host" in
        "stage1 "*-windows) parts="$parts pieces builds" ;;
        "stage1 aarch64-macos") ;;
        "stage1 "*) parts="$parts pieces" ;;
        esac
        for part in $parts; do
            start_case "$host" "" "$compare" 1 "$clang_id"
            if [ "$stage" = stage1 ]; then export TONIC_WINDOWS_CLANG_RUN_ID=; fi
            export TONIC_MSYS2_BASH=$stub/bin/msys2 TONIC_STAGE=$stage TONIC_PART=$part TONIC_KEEP_GOING=1 GITHUB_RUN_ATTEMPT=3
            execute_case > /dev/null || fail "$part of $host $stage failed"
            installs_what_it_uses "$part of $host $stage"
            ran=$(python3 -c 'import json, sys; print(*json.load(open(sys.argv[1])))' "$CASE_DIR/results/durations.json")
            case $part in
            all) whole=$ran ;;
            *) phases="$phases ${ran#install version}" ;;
            esac
            case "$stage $part" in
            "stage1 all" | "stage1 features")
                expect_eq "$(grep -Fxc tests/cache-all.sh "$SCRIPT_LOG")" 1 "cache-all in $host $part"
                expect_eq "$(cat "$CASE_DIR/results/cache-all.txt")" cache-all-output "cache-all output"
                ;;
            *)
                ! grep -Fxq tests/cache-all.sh "$SCRIPT_LOG" || fail "unexpected cache-all in $host $stage $part"
                [ ! -e "$CASE_DIR/results/cache-all.txt" ] || fail "unexpected cache-all output"
                ;;
            esac
            if [ "$part $stage" = "features stage2" ]; then
                expect_eq "$(cat "$CASE_DIR/results/features.json")" \
                    "{\"attempt\": \"3\", \"compiler\": \"$(. "$repo/tests/host.sh" && digest "$stub/tonic")\"}" "evidence of $host features"
            else
                [ ! -e "$CASE_DIR/results/features.json" ] || fail "$part of $host $stage claims to be the features"
            fi
        done
        if [ "$stage" = stage1 ]; then
            left=$(sed -n "s/^leaves $host *|//p" "$repo/.github/reach.txt")
            [ -n "$left" ] || [ "$host" != x86_64-macos ] || fail "what $host leaves is not read"
            for phase in $left; do
                case " $(echo $phases) " in
                *" $phase "*) ;;
                *) fail "$host leaves $phase to main's run, which does not run it there" ;;
                esac
            done
        fi
        expect_eq "$(printf '%s\n' $phases | sort)" "$(printf '%s\n' ${whole#install version} $shared | sort)" "the parts of $host $stage"
    done
done
start_case x86_64-linux cache-all 0 0 ""
export TONIC_STAGE=stage1 TONIC_PART=features TONIC_KEEP_GOING=1
status=0
execute_case > /dev/null 2> "$CASE_DIR/err" || status=$?
expect_eq "$status" 1 "failing cache-all in features"
expect_eq "$(cat "$CASE_DIR/results/failure-stage")" cache-all "cache-all failure stage"
expect_eq "$(cat "$CASE_DIR/results/cache-all.txt")" cache-all-output "failed cache-all output"
check_durations "$CASE_DIR/results/durations.json" "install version cache-all frontend determinism build-systems asan tsan runtimes"
start_case x86_64-linux "" 0 1 123
export TONIC_PART=tests
status=0
execute_case 2> /dev/null || status=$?
expect_eq "$status $(cat "$CASE_DIR/log")" "2 " "an unknown part"
for refused in "stage1 all cx" "stage1 features cxx" "stage2 all cxx"; do
    start_case x86_64-linux "" 0 1 ""
    read -r TONIC_STAGE TONIC_PART TONIC_PHASES <<< "$refused"
    export TONIC_STAGE TONIC_PART TONIC_PHASES
    status=0
    execute_case 2> /dev/null || status=$?
    expect_eq "$status $(cat "$CASE_DIR/log")" "2 " "the phases of $refused"
done
for refused in "x86_64-linux stage2 pieces" "x86_64-windows stage2 builds" "x86_64-linux stage1 builds" "aarch64-macos stage1 real" "aarch64-macos stage1 pieces"; do
    read -r refused_host refused_stage refused_part <<< "$refused"
    start_case "$refused_host" "" 0 1 123
    export TONIC_STAGE=$refused_stage TONIC_PART=$refused_part
    status=0
    execute_case 2> /dev/null || status=$?
    expect_eq "$status $(cat "$CASE_DIR/log")" "2 " "the part of $refused"
done
running=
for host in x86_64-linux aarch64-macos aarch64-windows; do
    for phases in short cxx "cmake-ar build-systems" "programs run-programs cache-programs"; do
        start_case "$host" "" 0 1 ""
        export TONIC_MSYS2_BASH=$stub/bin/msys2 TONIC_STAGE=stage1 TONIC_PHASES=$phases TONIC_KEEP_GOING=1 TONIC_WINDOWS_CLANG_RUN_ID=
        (
            execute_case > /dev/null || fail "$phases of $host failed"
            installs_what_it_uses "$phases of $host"
            expect_eq "$(python3 -c 'import json, sys; print(*sorted(json.load(open(sys.argv[1]))))' "$CASE_DIR/results/durations.json")" \
                "$(printf '%s\n' install version $phases | sort | tr '\n' ' ' | sed 's/ $//')" "the phases of $host"
            if [ "$phases" = short ]; then
                expect_eq "$(grep '^tests/' "$SCRIPT_LOG" | grep -v version | sort | tr '\n' ' ')" \
                    "tests/asan.sh tests/build-systems/run.sh tests/cxx.sh tests/system.sh tests/ubsan.sh " "the short test of $host"
            fi
        ) &
        running="$running $!"
    done
    for process in $running; do wait "$process"; done
    running=
done
start_case aarch64-macos "" 0 1 ""
export TONIC_STAGE=stage1 TONIC_PHASES="frontend upstream-driver" TONIC_KEEP_GOING=1
execute_case > /dev/null || fail "the driver phases failed"
check_durations "$CASE_DIR/results/durations.json" "install version frontend upstream-driver"
for script in asan build-systems/run cxx system ubsan; do
    start_case x86_64-linux "" 0 1 ""
    export TONIC_STAGE=stage1 TONIC_PHASES=short TONIC_KEEP_GOING=1 SCRIPT_FAIL=tests/$script.sh
    (
        status=0
        execute_case > /dev/null 2>&1 || status=$?
        expect_eq "$status" 1 "a short test whose tests/$script.sh fails"
    ) &
    running="$running $!"
done
for process in $running; do wait "$process"; done
echo "ok: a landing runs the phases it names, and a failed script of the short test is red"
echo "ok: the parts of a host run every phase of the whole, and only fetch the reference twice"

own_run() {
    local host=$1 part
    : > "$tmp/own-scripts"
    : > "$tmp/own-phases"
    for part in test features $([ "$host" = aarch64-macos ] || echo pieces); do
        start_case "$host" "" 0 1 ""
        export TONIC_STAGE=stage1 TONIC_KEEP_GOING=1 TONIC_PART=$part TONIC_SCOPE=$2 OWN_LOG=$tmp/own-targets
        : > "$OWN_LOG"
        execute_case > /dev/null || fail "$part of $host with scope $2 failed"
        cat "$SCRIPT_LOG" >> "$tmp/own-scripts"
        cat "$OWN_LOG" >> "$tmp/own-all-targets"
        python3 -c 'import json, sys; print(*json.load(open(sys.argv[1])), sep="\n")' "$CASE_DIR/results/durations.json" |
            grep -vx -e install -e version >> "$tmp/own-phases" || true
    done
}
for host in aarch64-macos x86_64-macos; do
    : > "$tmp/own-all-targets"
    own_run "$host" all
    sort "$tmp/own-phases" > "$tmp/whole-phases"
    grep '^tests/' "$tmp/own-scripts" | sort -u > "$tmp/whole-scripts"
    expect_eq "$(sort -u "$tmp/own-all-targets")" "       " "the targets of the whole on $host"
    : > "$tmp/own-all-targets"
    own_run "$host" own
    expect_eq "$(sort "$tmp/own-phases" | uniq -d)" "" "phases of $host that run twice"
    macs="aarch64-macos x86_64-macos"
    versions="$macs aarch64-macos.11.0 x86_64-macos.11.0"
    android="aarch64-linux-android x86_64-linux-android"
    programs=" "
    if [ "$host" = x86_64-macos ]; then programs=" $versions $android aarch64-ios aarch64-ios-simulator"; fi
    expect_eq "$(sort -u "$tmp/own-all-targets")" "$macs $android $macs $macs $macs $macs $macs $versions$programs" "the targets of $host with scope own"
    left=$(sort "$tmp/own-phases" | comm -13 - "$tmp/whole-phases" | tr '\n' ' ')
    left_scripts=$(grep '^tests/' "$tmp/own-scripts" | sort -u | comm -13 - "$tmp/whole-scripts" | tr '\n' ' ')
    case $host in
    aarch64-macos)
        expect_eq "$left" "" "the phases that the ARM Mac leaves out"
        expect_eq "$left_scripts" "$(printf '%s\n' $piece_scripts tests/piece-rebuild.sh | grep -Fxv tests/cache-cxx.sh | sort | tr '\n' ' ')" \
            "the scripts that the ARM Mac leaves out"
        ;;
    *) expect_eq "$left" "cache cache-all cmake-ar frontend " "the phases that the Intel Mac leaves out" ;;
    esac
done
for refused in "x86_64-linux stage1 own" "aarch64-macos stage2 own" "aarch64-macos stage1 none"; do
    start_case x86_64-linux "" 0 1 ""
    read -r TONIC_HOST TONIC_STAGE TONIC_SCOPE <<< "$refused"
    export TONIC_HOST TONIC_STAGE TONIC_SCOPE
    status=0
    execute_case 2> /dev/null || status=$?
    expect_eq "$status $(cat "$CASE_DIR/log")" "2 " "the scope of $refused"
done
echo "ok: a Mac leaves to the other hosts the phases and scripts named here and no other"

running=
for script in $scripts; do
    case $script in
    tests/bar/clang.sh) continue ;;
    tests/plugin.sh) host=aarch64-macos stage=stage2 skipped="bin/sudo tests/cache-all.sh tests/test_move.py $piece_scripts $driver_scripts" ;;
    tests/upstream/tools/build.sh) continue ;;
    *) host=x86_64-linux stage=stage1 skipped=tests/plugin.sh ;;
    esac
    case_index=$((case_index + 1))
    (
        run_scripts "$host" "$stage" "$script"
        [ "$status" -ne 0 ] || fail "failing $script was not propagated"
        expect_eq "$(sort "$SCRIPT_LOG")" "$(scripts_except $skipped)" "failing $script stopped a later script"
    ) &
    running="$running $!"
    if [ "$(echo $running | wc -w)" -ge 4 ]; then
        for process in $running; do wait "$process"; done
        running=
    fi
done
for process in $running; do wait "$process"; done
echo "ok: a failing script hides no other script"

echo "all test-host fixtures passed"
