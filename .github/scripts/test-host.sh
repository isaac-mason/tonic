#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$root"
. "$root/tests/rows.sh"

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
build_systems="cmake meson autotools make cargo cgo"
if [ "$host_os" = windows ]; then build_systems="cmake meson make cargo cgo"; fi
strict_update=${TONIC_BAR_STRICT_UPDATE:-0}
stage=${TONIC_STAGE:-stage2}
case $stage in
stage1 | stage2) ;;
*)
    echo "test-host: unsupported stage: $stage" >&2
    exit 2
    ;;
esac
keep_going=${TONIC_KEEP_GOING:-0}
part=${TONIC_PART:-all}
case $part in
all | test | features) ;;
pieces | builds)
    case "$part $stage $host" in
    "pieces stage1 x86_64-macos" | "pieces stage1 "*-linux | *" stage1 "*-windows) ;;
    *)
        echo "test-host: $host $stage has no part $part" >&2
        exit 2
        ;;
    esac
    ;;
*)
    echo "test-host: unsupported part: $part" >&2
    exit 2
    ;;
esac
# A landing names the phases that its change can break.
phases=${TONIC_PHASES:-}
for phase in $phases; do
    if [ "$part $stage" != "all stage1" ] || ! grep -Eq "^([^#]* )?run_phase $phase phase_" "$root/.github/scripts/test-host.sh"; then
        echo "test-host: unsupported phase: $phase" >&2
        exit 2
    fi
done
builds_phases=
case $stage in
stage1)
    # A part that uses the libraries of every target takes minutes to build them, so few parts do.
    if [ "$host_os" = windows ]; then
        test_phases="cache-programs programs run-programs rc build-systems"
        pieces_phases="cache pieces"
        builds_phases="frontend cmake-ar cxx runtimes"
    elif [ "$host" = aarch64-macos ]; then
        # Two of the five Macs are free for this host, and a third part would wait for one of them.
        test_phases="cache cache-programs rc build-systems pieces upstream-driver ubsan real"
        pieces_phases=
    else
        test_phases="cmake-ar cache cache-programs programs run-programs cxx rc upstream-driver ubsan"
        pieces_phases="pieces real"
    fi
    ;;
stage2) test_phases="plugin update cache-programs programs run-programs ubsan asan tsan bar" pieces_phases= ;;
esac
scope=${TONIC_SCOPE:-all}
left_phases=
case "$scope $stage $host" in
all\ *) ;;
"own stage1 aarch64-macos") ;;
"own stage1 x86_64-macos")
    test_phases="cache-programs cxx rc ubsan"
    pieces_phases="pieces real"
    left_phases="cache-all frontend cmake-ar cache"
    ;;
*)
    echo "test-host: $host $stage has no scope $scope" >&2
    exit 2
    ;;
esac
if [ "$scope" = own ]; then
    # The other hosts build for the other targets.
    macs="aarch64-macos x86_64-macos"
    android="aarch64-linux-android x86_64-linux-android"
    export TONIC_BUILD_SYSTEMS_TARGETS=$macs TONIC_REAL_TARGETS=$macs TONIC_CXX_TARGETS="$macs $android" TONIC_ASAN_TARGETS=$macs \
        TONIC_TSAN_TARGETS=$macs TONIC_RUNTIMES_TARGETS=$macs TONIC_UBSAN_TARGETS="$macs aarch64-macos.11.0 x86_64-macos.11.0"
    if [ "$host" = x86_64-macos ]; then export TONIC_PROGRAMS_TARGETS="$TONIC_UBSAN_TARGETS $android aarch64-ios aarch64-ios-simulator"; fi
fi
failed_phases=

mkdir -p "$results" "$work"
results=$(cd "$results" && pwd)
work=$(cd "$work" && pwd)
timings=$results/.durations.tsv

if [ "$mode" = pre ]; then
    : > "$timings"
    rm -f "$results/durations.json" "$results/.failed-phases" "$results/failure-stage"
else
    [ -f "$timings" ] || : > "$timings"
    if [ -f "$results/.failed-phases" ]; then failed_phases=$(cat "$results/.failed-phases"); fi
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

check() {
    "$@" || {
        echo "test-host: $* failed" >&2
        failed_check=1
    }
}

timed_check() {
    local start=$SECONDS status=0
    "$@" || status=$?
    echo "test-host: $* took $((SECONDS - start)) seconds"
    [ "$status" -eq 0 ] || echo "test-host: $* failed" >&2
    return "$status"
}

check_together() {
    row timed_check "$@"
}

run_together() {
    local TONIC_TEST_JOBS=2
    run_rows
    [ "$rows_failed" -eq 0 ] || failed_check=1
}

in_part() {
    case " $left_phases " in
    *" $1 "*) return 1 ;;
    esac
    case " $phases " in
    *" $1 "*) return 0 ;;
    esac
    if [ -n "$phases" ] || [ "$1" = short ]; then
        [ "$1" = install ] || [ "$1" = version ]
        return
    fi
    case "$part install version reference " in
    all\ * | *" $1 "*) return 0 ;;
    esac
    case " $test_phases " in
    *" $1 "*) [ "$part" = test ]; return ;;
    esac
    case " $pieces_phases " in
    *" $1 "*) [ "$part" = pieces ]; return ;;
    esac
    case " $builds_phases " in
    *" $1 "*) [ "$part" = builds ] ;;
    *) [ "$part" = features ] ;;
    esac
}

run_phase() {
    local phase=$1 start end status
    in_part "$phase" || return 0
    shift
    start=$(date +%s)
    set +e
    ( set -eo pipefail; failed_check=0; "$@"; [ "$failed_check" = 0 ] )
    status=$?
    set -e
    end=$(date +%s)
    record_duration "$phase" "$((end - start))"
    if [ "$status" -ne 0 ] && [ "$keep_going" = 1 ]; then
        echo "test-host: $phase failed" >&2
        failed_phases="$failed_phases $phase"
        return 0
    fi
    return "$status"
}

phase_install() {
    if [ "$host_os" = linux ]; then
        check sudo apt-get install -y musl zstd
    fi
    if in_part build-systems || in_part short; then check .github/scripts/build-systems.sh; fi
}

phase_version() {
    tests/version.sh "$tonic" "$host" "$stage"
}

phase_plugin() {
    if [ -z "$headers" ] || [ ! -d "$headers" ]; then
        echo "test-host: unpacked Clang headers directory is missing for $host: $headers" >&2
        return 1
    fi
    tests/plugin.sh "$tonic" "$headers"
}

phase_update() {
    export CMAKE_GENERATOR=Ninja
    if [ "$strict_update" = 1 ]; then
        tests/bar/update.sh "$tonic" "$results" --strict
    else
        tests/bar/update.sh "$tonic" "$results"
    fi
}

phase_frontend() {
    begin_rows "$work/rows"
    check_together tests/frontend.sh "$tonic"
    check_together tests/link-defaults.sh "$tonic"
    check_together tests/macos-unwind.sh "$tonic"
    check_together tests/driver-options.sh "$tonic"
    check_together tests/library-pairs.sh "$tonic"
    check_together "$(command -v python3 || command -v python)" -B tests/linker-wrapper.py "$tonic"
    check_together "$(command -v python3 || command -v python)" -B tests/unicode.py "$tonic"
    check_together "$(command -v python3 || command -v python)" -B tests/compile-database.py "$tonic"
    check_together "$(command -v python3 || command -v python)" -B tests/scan-deps.py "$tonic"
    check_together tests/driver-jobs.sh "$tonic"
    check_together tests/mingw-libc.sh "$tonic" "$host"
    check_together tests/system.sh "$tonic"
    check_together tests/libcxx-config.sh "$tonic"
    check_together tests/glibc-symbols.sh "$tonic"
    check_together "$(command -v python3 || command -v python)" -B tests/macos-images.py "$tonic"
    check_together "$(command -v python3 || command -v python)" -B tests/android.py "$tonic"
    check_together "$(command -v python3 || command -v python)" -B tests/ios.py "$tonic"
    run_together
}

phase_cmake_ar() {
    begin_rows "$work/rows"
    check_together tests/cmake-ar.sh "$tonic"
    check_together tests/cmake-checks.sh "$tonic"
    check_together "$(command -v python3 || command -v python)" -B tests/cmake-macos.py "$tonic"
    run_together
}

phase_cache() {
    begin_rows "$work/rows"
    check_together tests/piece-identity.sh "$tonic"
    check_together tests/piece-stale.sh "$tonic"
    [ "$scope" = own ] || check_together tests/piece-rebuild.sh "$tonic"
    check_together tests/cache-use.sh "$tonic"
    check_together tests/cache-faults.sh "$tonic"
    check_together tests/small-disk.sh "$tonic"
    run_together
}

phase_cache_programs() {
    tests/cache-programs.sh "$tonic" "$root/llvm-project" "$work/upstream-tools" | tee "$results/cache-programs.txt"
}

phase_build_systems() {
    local failed=0 environment=UCRT64
    TONIC_BUILD_SYSTEMS="$build_systems" TONIC_BUILD_SYSTEMS_REQUIRED="$build_systems" \
        tests/build-systems/run.sh "$tonic" "$work/build-systems" | tee "$results/build-systems.txt" || failed=1
    if [ "$host_os" = windows ]; then
        if [ "$host" = aarch64-windows ]; then environment=CLANGARM64; fi
        MSYSTEM=$environment "${TONIC_MSYS2_BASH:-/c/msys64/usr/bin/bash.exe}" -lc 'exec env "$@"' bash \
            TONIC_HOST="$host" LOCALAPPDATA="${LOCALAPPDATA:-}" TONIC_BUILD_SYSTEMS=autotools TONIC_BUILD_SYSTEMS_REQUIRED=autotools \
            "$root/tests/build-systems/run.sh" "$tonic" "$work/build-systems-msys2" |
            tee -a "$results/build-systems.txt" || failed=1
    fi
    return $failed
}

phase_determinism() {
    tests/determinism.sh "$tonic" | tee "$results/determinism.txt"
}

phase_programs() {
    tests/programs.sh "$tonic" "$work/programs" | tee "$results/programs.txt"
}

phase_run_programs() {
    tests/run-programs.sh "$work/programs" | tee "$results/program-runs.txt"
}

phase_cxx() {
    tests/cxx.sh "$tonic" "$work/cxx" | tee "$results/cxx.txt"
}

phase_rc() {
    tests/rc.sh "$tonic"
}

phase_cache_all() {
    TONIC_LLVM_SOURCE=none TONIC_COLD_CACHE_DIR=$TONIC_GLOBAL_CACHE_DIR tests/cache-all.sh "$tonic" "$(dirname "$tonic")/lib" | tee "$results/cache-all.txt"
}

phase_pieces() {
    local lib
    lib=$(dirname "$tonic")/lib
    export TONIC_LLVM_SOURCE=none
    # GitHub's Windows machines copy an install much faster on this disk than on the one with the temporary folder.
    if [ "$host_os" = windows ] && [ -d /d ]; then
        mkdir -p /d/t
        export TMPDIR=/d/t TMP=/d/t TEMP=/d/t
    fi
    begin_rows "$work/rows"
    check_together "$(command -v python3 || command -v python)" -B tests/test_move.py "$tonic"
    if [ "$scope" = own ]; then
        [ "$host" = x86_64-macos ] || check_together tests/cache-cxx.sh "$tonic" "$lib"
        run_together
        return
    fi
    check_together tests/cache-builtins.sh "$tonic" "$lib"
    check_together tests/cache-musl.sh "$tonic" "$lib"
    check_together tests/cache-glibc.sh "$tonic" "$lib"
    check_together tests/cache-glibc-stubs.sh "$tonic" "$lib"
    check_together tests/cache-mingw.sh "$tonic" "$lib"
    check_together tests/cache-unwind.sh "$tonic" "$lib"
    check_together tests/cache-cxx.sh "$tonic" "$lib"
    check_together tests/cache-ubsan.sh "$tonic" "$lib"
    check_together tests/cache-asan.sh "$tonic" "$lib"
    check_together tests/cache-tsan.sh "$tonic" "$lib"
    run_together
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

phase_runtimes() {
    tests/runtimes.sh "$tonic" "$work/runtimes" | tee "$results/runtimes.txt"
}

phase_short() {
    local native
    case $host in
    *-linux) native="$host-musl $host-gnu" ;;
    *-windows) native=$host-gnu ;;
    *) native=$host ;;
    esac
    begin_rows "$work/rows"
    check_together env TONIC_BUILD_SYSTEMS_TARGETS="$native" TONIC_BUILD_SYSTEMS="$build_systems" TONIC_BUILD_SYSTEMS_REQUIRED="$build_systems" \
        tests/build-systems/run.sh "$tonic" "$work/build-systems"
    check_together env TONIC_SYSTEM_TARGETS="$native" tests/system.sh "$tonic"
    check_together env TONIC_CXX_TARGETS="$native" tests/cxx.sh "$tonic" "$work/cxx"
    check_together env TONIC_ASAN_TARGETS="$native" tests/asan.sh "$tonic" "$work/asan"
    check_together env TONIC_UBSAN_TARGETS="$native" tests/ubsan.sh "$tonic" "$work/ubsan"
    run_together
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

phase_commands() {
    "$(command -v python3 || command -v python)" -B tests/upstream/commands.py "$tonic" \
        "$(cat "$work/reference/selected")" | tee "$results/commands.txt"
}

phase_upstream_driver() {
    tests/upstream/tools/build.sh "$tonic" "$root/llvm-project" "$work/upstream-tools"
    tests/upstream/driver/run.sh "$tonic" "$root/llvm-project" "$work/upstream-tools/bin" "$work/upstream-driver" |
        tee "$results/upstream-driver.txt"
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
    if [ "$host_os" = macos ] && [ "$stage" = stage2 ]; then
        run_phase plugin phase_plugin
    fi
    if [ -n "$failed_phases" ]; then printf '%s\n' "$failed_phases" > "$results/.failed-phases"; fi
    exit 0
fi

if [ -n "$clang_run_id" ]; then
    if [ "$part" = features ]; then
        compiler=$(. "$root/tests/host.sh" && digest "$tonic")
        printf '{"attempt": "%s", "compiler": "%s"}\n' "${GITHUB_RUN_ATTEMPT:-}" "$compiler" > "$results/features.json"
    fi
    run_phase update phase_update
fi
if [ "$stage" = stage1 ]; then
    export TONIC_GLOBAL_CACHE_DIR=$work/cache
    run_phase cache-all phase_cache_all
fi
run_phase short phase_short
run_phase frontend phase_frontend
run_phase cmake-ar phase_cmake_ar
run_phase cache phase_cache
run_phase cache-programs phase_cache_programs
run_phase determinism phase_determinism
run_phase programs phase_programs
run_phase run-programs phase_run_programs
run_phase cxx phase_cxx
run_phase rc phase_rc
run_phase build-systems phase_build_systems
if [ "$stage" = stage1 ]; then
    run_phase pieces phase_pieces
    case $host in
    aarch64-macos | *-linux) run_phase upstream-driver phase_upstream_driver ;;
    esac
fi
run_phase ubsan phase_ubsan
run_phase asan phase_asan
run_phase tsan phase_tsan
run_phase runtimes phase_runtimes
case $compare_link in
1 | true | yes | on) run_phase control phase_control ;;
esac
run_phase real phase_real
if [ -n "$clang_run_id" ]; then
    run_phase reference phase_reference
    run_phase commands phase_commands
    run_phase bar phase_bar
fi
if [ -n "$failed_phases" ]; then
    echo "test-host: failed phases:$failed_phases" >&2
    printf '%s\n' $failed_phases > "$results/failure-stage"
    exit 1
fi
