#!/usr/bin/env bash
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/tonic-test-host.XXXXXX")
tmp=$(cd "$tmp" && pwd)
trap 'rm -rf "$tmp"' EXIT
stub=$tmp/repo
mkdir -p "$stub/.github/scripts" "$stub/tests/bar" "$stub/tests/real" "$stub/bin"
stub=$(cd "$stub" && pwd)
cp "$repo/.github/scripts/test-host.sh" "$stub/.github/scripts/test-host.sh"
chmod +x "$stub/.github/scripts/test-host.sh"
: > "$stub/tonic"
chmod +x "$stub/tonic"
printf 'archive\n' > "$stub/archive.tar"
printf 'control\n' > "$stub/control.tar"

write_stub() {
    local path=$1
    mkdir -p "$(dirname "$stub/$path")"
    cat > "$stub/$path"
    chmod +x "$stub/$path"
}

write_stub bin/sudo <<'EOF'
#!/bin/sh
echo "install $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != install ] || exit 1
EOF

write_stub tests/version.sh <<'EOF'
#!/bin/sh
echo "version $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != version ] || exit 1
EOF

write_stub tests/plugin.sh <<'EOF'
#!/bin/sh
echo "plugin $*" >> "$TEST_LOG"
[ -d "$2" ] || { echo "plugin: missing headers $2" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != plugin ] || exit 1
EOF

write_stub tests/bar/update.sh <<'EOF'
#!/bin/sh
echo "update $*" >> "$TEST_LOG"
printf '%s\n' "$*" >> "$UPDATE_LOG"
[ "${PHASE_FAIL:-}" != update ] || exit 1
EOF

write_stub tests/frontend.sh <<'EOF'
#!/bin/sh
echo "frontend $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != frontend ] || exit 1
EOF
write_stub tests/glibc-symbols.sh <<'EOF'
#!/bin/sh
exit 0
EOF
write_stub tests/macos-images.py <<'EOF'
raise SystemExit(0)
EOF
write_stub tests/link-defaults.sh <<'EOF'
#!/bin/sh
exit 0
EOF
write_stub tests/driver-options.sh <<'EOF'
#!/bin/sh
exit 0
EOF
write_stub tests/mingw-libc.sh <<'EOF'
#!/bin/sh
exit 0
EOF
write_stub tests/libcxx-config.sh <<'EOF'
#!/bin/sh
exit 0
EOF

write_stub tests/cmake-ar.sh <<'EOF'
#!/bin/sh
echo "cmake-ar $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != cmake-ar ] || exit 1
EOF

write_stub tests/cmake-checks.sh <<'EOF'
#!/bin/sh
exit 0
EOF

write_stub tests/piece-identity.sh <<'EOF'
#!/bin/sh
echo "cache $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != cache ] || exit 1
EOF
write_stub tests/cache-use.sh <<'EOF'
#!/bin/sh
exit 0
EOF

write_stub .github/scripts/build-systems.sh <<'EOF'
#!/bin/sh
exit 0
EOF

write_stub tests/build-systems/run.sh <<'EOF'
#!/bin/sh
echo "build-systems $*" >> "$TEST_LOG"
[ -n "${TONIC_BUILD_SYSTEMS_REQUIRED:-}" ] || { echo "build-systems: nothing is required" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != build-systems ] || exit 1
EOF

write_stub tests/determinism.sh <<'EOF'
#!/bin/sh
echo "determinism $*" >> "$TEST_LOG"
echo determinism-output
[ "${PHASE_FAIL:-}" != determinism ] || exit 1
EOF

write_stub tests/programs.sh <<'EOF'
#!/bin/sh
echo "programs $*" >> "$TEST_LOG"
mkdir -p "$2"
printf 'marker\n' > "$2/marker"
echo program-output
[ "${PHASE_FAIL:-}" != programs ] || exit 1
EOF

write_stub tests/run-programs.sh <<'EOF'
#!/bin/sh
echo "run-programs $*" >> "$TEST_LOG"
[ -f "$1/marker" ] || { echo "run-programs: missing program binaries in $1" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != run-programs ] || exit 1
EOF

write_stub tests/cxx.sh <<'EOF'
#!/bin/sh
echo "cxx $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != cxx ] || exit 1
EOF

write_stub tests/rc.sh <<'EOF'
#!/bin/sh
echo "rc $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != rc ] || exit 1
EOF

write_stub tests/cache-all.sh <<'EOF'
#!/bin/sh
echo "pieces $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != pieces ] || exit 1
EOF

write_stub tests/ubsan.sh <<'EOF'
#!/bin/sh
echo "ubsan $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != ubsan ] || exit 1
EOF

write_stub tests/asan.sh <<'EOF'
#!/bin/sh
echo "asan $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != asan ] || exit 1
EOF

write_stub tests/tsan.sh <<'EOF'
#!/bin/sh
echo "tsan $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != tsan ] || exit 1
EOF

write_stub tests/runtimes.sh <<'EOF'
#!/bin/sh
echo "runtimes $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != runtimes ] || exit 1
EOF

write_stub .github/scripts/control.sh <<'EOF'
#!/bin/sh
echo "control $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != control ] || exit 1
EOF

write_stub tests/real/run.sh <<'EOF'
#!/bin/sh
echo "real $*" >> "$TEST_LOG"
[ "${PHASE_FAIL:-}" != real ] || exit 1
EOF

write_stub tests/bar/clang.sh <<'EOF'
#!/bin/sh
echo "reference $*" >> "$TEST_LOG"
dir=$3
mkdir -p "$dir"
echo clang-baseline > "$dir/baseline.txt"
echo clang-version > "$dir/version.txt"
echo "$ROOT/fake-clang" > "$dir/path"
[ "${PHASE_FAIL:-}" != reference ] || exit 1
EOF

write_stub tests/bar.sh <<'EOF'
#!/bin/sh
echo "bar $*" >> "$TEST_LOG"
[ "${TONIC_BAR_EARLY_UPDATE:-}" = 1 ] || { echo "bar: TONIC_BAR_EARLY_UPDATE is not 1" >&2; exit 1; }
[ "${TONIC_BAR_REUSE:-}" = 1 ] || { echo "bar: TONIC_BAR_REUSE is not 1" >&2; exit 1; }
[ -n "${CLANG_RUN_ID:-}" ] || { echo "bar: CLANG_RUN_ID is empty" >&2; exit 1; }
[ -n "${TONIC_BAR_HOST:-}" ] || { echo "bar: TONIC_BAR_HOST is empty" >&2; exit 1; }
[ "${CMAKE_GENERATOR:-}" = Ninja ] || { echo "bar: CMAKE_GENERATOR is not Ninja" >&2; exit 1; }
[ -f "$4/programs/marker" ] || { echo "bar: missing program binaries in $4/programs" >&2; exit 1; }
grep -Fq 'program-output' "$5/programs.txt" || { echo "bar: missing program output in $5/programs.txt" >&2; exit 1; }
[ -s "$3" ] || { echo "bar: missing archive path" >&2; exit 1; }
[ "${PHASE_FAIL:-}" != bar ] || exit 1
EOF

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
        out="$out update frontend cmake-ar build-systems cache determinism programs run-programs cxx rc ubsan asan tsan runtimes"
        if [ "$compare" = 1 ]; then out="$out control"; fi
        out="$out real reference bar"
    else
        out="$out frontend cmake-ar build-systems cache determinism programs run-programs cxx rc ubsan asan tsan runtimes"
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

for phase in install version plugin update frontend cmake-ar build-systems cache determinism programs run-programs cxx rc ubsan asan tsan runtimes control real reference bar; do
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

stage1_run=$(sequence_for aarch64-macos 0 0 "" | sed 's/^install version plugin //; s/ rc / rc pieces /')
start_case aarch64-macos "" 0 0 ""
export TONIC_STAGE=stage1 TONIC_KEEP_GOING=1
status=0
execute_case || status=$?
expect_eq "$status" 0 "stage 1 run"
expect_eq "$(log_phases "$CASE_DIR/log")" "version $stage1_run" "stage 1 phase order"
grep -Fq "version $stub/tonic aarch64-macos stage1" "$CASE_DIR/log" || fail "stage 1 version argument missing"
echo "ok: a stage 1 compiler builds its pieces and needs no plugin headers"

for phase in frontend run-programs real; do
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
echo "ok: TONIC_KEEP_GOING runs every phase and still fails"

echo "all test-host fixtures passed"
