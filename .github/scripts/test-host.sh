#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$root"

mode=${1:-}
case $mode in
pre | run) ;;
*)
    echo "usage: .github/scripts/test-host.sh pre|run" >&2
    exit 2
    ;;
esac

host=${TONIC_HOST:?TONIC_HOST is required}
case $host in
*-macos) host_os=macos ;;
*-linux) host_os=linux ;;
*-windows) host_os=windows ;;
*)
    echo "test-host: unsupported host: $host" >&2
    exit 2
    ;;
esac

tonic=${TONIC_EXECUTABLE:?TONIC_EXECUTABLE is required}
tonic=$(cd "$(dirname "$tonic")" && pwd)/$(basename "$tonic")
archive=${TONIC_ARCHIVE:-}
results=${TONIC_RESULTS:-results}
work=${TONIC_WORK:-${RUNNER_TEMP:-$root/build/test-host}}
headers=${TONIC_HEADERS:-}
clang_run_id=${TONIC_CLANG_RUN_ID:-}
if [ "$host" = x86_64-windows ] && [ -n "${TONIC_WINDOWS_CLANG_RUN_ID:-}" ]; then
    clang_run_id=$TONIC_WINDOWS_CLANG_RUN_ID
fi
control=${TONIC_CONTROL:-}
compare_link=${TONIC_COMPARE_LINK:-0}
strict_update=${TONIC_BAR_STRICT_UPDATE:-0}

mkdir -p "$results" "$work"
results=$(cd "$results" && pwd)
work=$(cd "$work" && pwd)
timings=$results/.durations.tsv

if [ "$mode" = pre ]; then
    : > "$timings"
    rm -f "$results/durations.json"
else
    [ -f "$timings" ] || : > "$timings"
fi

record_duration() {
    local phase=$1 seconds=$2 sep=
    printf '%s %s\n' "$phase" "$seconds" >> "$timings"
    {
        printf '{\n'
        while read -r name value; do
            if [ -n "$sep" ]; then
                printf ',\n'
            fi
            printf '  "%s": %s' "$name" "$value"
            sep=1
        done < "$timings"
        printf '\n}\n'
    } > "$results/durations.json"
}

run_phase() {
    local phase=$1 start end status
    shift
    start=$(date +%s)
    set +e
    ( set -eo pipefail; "$@" )
    status=$?
    set -e
    end=$(date +%s)
    record_duration "$phase" "$((end - start))"
    return "$status"
}

phase_install() {
    if [ "$host_os" = linux ]; then
        sudo apt-get install -y musl zstd
    fi
}

phase_version() {
    tests/version.sh "$tonic" "$host" stage2
}

phase_plugin() {
    if [ -z "$headers" ] || [ ! -d "$headers" ]; then
        echo "test-host: unpacked Clang headers directory is missing for $host: $headers" >&2
        return 1
    fi
    tests/plugin.sh "$tonic" "$headers"
}

phase_update() {
    if [ "$strict_update" = 1 ]; then
        tests/bar/update.sh "$tonic" "$results" --strict
    else
        tests/bar/update.sh "$tonic" "$results"
    fi
}

phase_frontend() {
    tests/frontend.sh "$tonic"
}

phase_cmake_ar() {
    tests/cmake-ar.sh "$tonic"
}

phase_determinism() {
    tests/determinism.sh "$tonic" | tee "$results/determinism.txt"
}

phase_programs() {
    tests/programs.sh "$tonic" "$work/programs" | tee "$results/programs.txt"
}

phase_ubsan() {
    tests/ubsan.sh "$tonic" "$work/ubsan" | tee "$results/ubsan.txt"
}

phase_asan() {
    tests/asan.sh "$tonic" "$work/asan" | tee "$results/asan.txt"
}

phase_tsan() {
    tests/tsan.sh "$tonic" "$work/tsan" | tee "$results/tsan.txt"
}

phase_control() {
    local target suffix
    case $host in
    *-macos) target=$host suffix= ;;
    *-linux) target=$host-musl suffix= ;;
    *-windows) target=$host-gnu suffix=.exe ;;
    esac
    .github/scripts/control.sh compare true "$target" "$suffix" \
        --release "$(dirname "$tonic")" --control "$control" --scratch "$work/control"
}

phase_real() {
    tests/real/run.sh "$tonic" "$work/real" | tee "$results/real.txt"
}

phase_reference() {
    local clang
    tests/bar/clang.sh "$host" "$clang_run_id" "$work/reference"
    cp "$work/reference/baseline.txt" "$work/reference/version.txt" "$results/"
    clang=$(cat "$work/reference/path")
    printf '%s\n' "$clang" > "$work/reference/selected"
}

phase_bar() {
    local clang
    if [ -z "$archive" ]; then
        echo "test-host: TONIC_ARCHIVE is required when clang-run-id is set" >&2
        return 1
    fi
    clang=$(cat "$work/reference/selected")
    TONIC_BAR_HOST="$host" \
        CLANG_RUN_ID="$clang_run_id" \
        TONIC_BAR_REUSE=1 \
        TONIC_BAR_EARLY_UPDATE=1 \
        CMAKE_GENERATOR=Ninja \
        tests/bar.sh "$tonic" "$clang" "$archive" "$work" "$results"
}

if [ "$mode" = pre ]; then
    run_phase install phase_install
    run_phase version phase_version
    if [ "$host_os" = macos ]; then
        run_phase plugin phase_plugin
    fi
    exit 0
fi

if [ -n "$clang_run_id" ]; then
    run_phase update phase_update
fi
run_phase frontend phase_frontend
run_phase cmake-ar phase_cmake_ar
run_phase determinism phase_determinism
run_phase programs phase_programs
run_phase ubsan phase_ubsan
run_phase asan phase_asan
run_phase tsan phase_tsan
case $compare_link in
1 | true | yes | on) run_phase control phase_control ;;
esac
run_phase real phase_real
if [ -n "$clang_run_id" ]; then
    run_phase reference phase_reference
    run_phase bar phase_bar
fi
