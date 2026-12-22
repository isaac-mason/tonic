#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd)
. "$here/host.sh"
targets=${TONIC_RUNTIMES_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"}
only=${TONIC_RUNTIMES:-}
programs=$here/programs/runtimes
failed=0
passed=
python=$(command -v python3 || command -v python)

begin() {
    name=$1
    if [ -n "$only" ]; then
        case " $only " in
        *" $name "*) ;;
        *) return 1 ;;
        esac
    fi
    directory=$output/$target/$name
    rm -rf "${output:?}/${target:?}/${name:?}"
    mkdir -p "$directory"
    log=$directory/log.txt
}

fail() {
    printf '%s %s failed(%s)\n' "$target" "$name" "$1"
    cat "$log"
    failed=1
}

runs() {
    begin "$1" || return 0
    expected=$2
    wanted=$3
    variable=$4
    language=$5
    source=$6
    shift 6
    if ! (cd "$directory" && "$tonic" "$language" -target "$target" -g "$programs/$source" "$@" -o "$name$extension") > "$log" 2>&1; then
        fail build
        return 0
    fi
    status=0
    run_target "$target" "$directory" env "$variable" "$directory/$name$extension" $arguments > "$log" 2>&1 || status=$?
    if [ $status -eq 77 ]; then
        printf '%s %s built\n' "$target" "$name"
        return 0
    fi
    if { [ "$wanted" = zero ] && [ $status -ne 0 ]; } || { [ "$wanted" = nonzero ] && [ $status -eq 0 ]; } ||
        ! grep -q "$expected" "$log"; then
        fail "$status"
        return 0
    fi
    if [ -n "$written" ]; then
        found=
        for path in "$directory"/$written; do
            if [ -s "$path" ]; then found=$path; fi
        done
        if [ -z "$found" ]; then
            fail "no-$written"
            return 0
        fi
        "$python" -B "$here/profile-data.py" "$found" > "$log" 2>&1 || true
        if [ "$(tr -d '\r' < "$log")" != "$contents" ]; then
            fail contents
            return 0
        fi
    fi
    printf '%s %s passed\n' "$target" "$name"
    passed="$passed $target/$name"
}

refused() {
    begin "$1" || return 0
    message=$2
    shift 2
    if "$tonic" cc -target "$target" "$programs/call.c" "$@" -o "$directory/$name$extension" > "$log" 2>&1 ||
        ! grep -Fq -- "$message" "$log" || grep -q 'undefined symbol' "$log"; then
        fail accepted
        return 0
    fi
    printf '%s %s refused\n' "$target" "$name"
}

compiles() {
    begin "$1" || return 0
    shift
    if ! "$tonic" cc -target "$target" "$programs/call.c" "$@" -c -o "$directory/$name.o" > "$log" 2>&1; then
        fail compile
        return 0
    fi
    printf '%s %s compiled\n' "$target" "$name"
}

unsupported() {
    refused "$1" "$2 is not supported for ${target%%.*}" $3
    compiles "$1-object" $3
}

rejected() {
    refused "$1" "unsupported option '$2'" $2
}

for target in $targets; do
    extension=
    arguments=
    case $target in
    *-windows-gnu) extension=.exe ;;
    esac

    written=profile.profraw
    contents='raw functions=2 counts=0,1,1'
    runs profile 'profiled 0' zero LLVM_PROFILE_FILE=profile.profraw cc profile.c -fprofile-instr-generate -fcoverage-mapping
    runs profile-ir 'profiled 0' zero LLVM_PROFILE_FILE=profile.profraw cc profile.c -fprofile-generate
    written='*profile.gcda'
    contents='gcda functions=2 counts=0,1,1'
    runs coverage 'profiled 0' zero TONIC=1 cc profile.c --coverage
    written=

    case $target in
    *-windows-gnu)
        unsupported minimal 'The minimal UndefinedBehaviorSanitizer runtime' '-fsanitize=undefined -fsanitize-minimal-runtime'
        for sanitizer in leak memory hwaddress dataflow realtime type numerical thread scudo safe-stack fuzzer; do
            rejected "$sanitizer" "-fsanitize=$sanitizer"
        done
        rejected xray -fxray-instrument
        unsupported gprof 'Profiling with -pg' -pg
        continue
        ;;
    esac

    runs leak 'LeakSanitizer: detected memory leaks' nonzero LSAN_OPTIONS=symbolize=0 cc leak.c -fsanitize=leak
    runs leak-cxx 'LeakSanitizer: detected memory leaks' nonzero LSAN_OPTIONS=symbolize=0 c++ leak.cpp -fsanitize=leak
    runs freed ran zero LSAN_OPTIONS=symbolize=0 cc freed.c -fsanitize=leak
    case $target in
    *-linux-*)
        runs leak-asan 'LeakSanitizer: detected memory leaks' nonzero ASAN_OPTIONS=symbolize=0 cc leak.c -fsanitize=address
        unsupported memory MemorySanitizer -fsanitize=memory
        unsupported hwaddress HWAddressSanitizer -fsanitize=hwaddress
        unsupported dataflow DataFlowSanitizer -fsanitize=dataflow
        unsupported realtime RealtimeSanitizer -fsanitize=realtime
        unsupported type TypeSanitizer -fsanitize=type
        unsupported minimal 'The minimal UndefinedBehaviorSanitizer runtime' '-fsanitize=undefined -fsanitize-minimal-runtime'
        unsupported fuzzer libFuzzer -fsanitize=fuzzer
        unsupported safe-stack SafeStack -fsanitize=safe-stack
        unsupported scudo Scudo -fsanitize=scudo
        unsupported gprof 'Profiling with -pg' -pg
        refused shared 'the shared AddressSanitizer runtime is not supported' '-fsanitize=address' -shared-libsan
        case $target in
        x86_64-*) unsupported numerical NumericalStabilitySanitizer -fsanitize=numerical ;;
        *) rejected numerical -fsanitize=numerical ;;
        esac
        ;;
    *-macos)
        for sanitizer in address undefined realtime thread; do
            refused "static-$sanitizer" 'runtime is not supported on darwin' "-fsanitize=$sanitizer" -static-libsan
        done
        runs realtime 'RealtimeSanitizer: unsafe-library-call' nonzero RTSAN_OPTIONS=symbolize=0 cc realtime.c -fsanitize=realtime
        runs type 'TypeSanitizer: type-aliasing-violation' any TYSAN_OPTIONS=symbolize=0 cc type.c -fsanitize=type
        runs minimal 'ubsan: add-overflow' any TONIC=1 cc minimal.c -fsanitize=signed-integer-overflow -fsanitize-minimal-runtime
        arguments="-seed=1 -runs=2000000 -error_exitcode=1"
        runs fuzzer 'libFuzzer: deadly signal' nonzero ASAN_OPTIONS=symbolize=0 cc fuzzer.c -fsanitize=fuzzer
        runs fuzzer-cxx 'libFuzzer: deadly signal' nonzero ASAN_OPTIONS=symbolize=0 c++ fuzzer.cpp -fsanitize=fuzzer
        arguments=
        for sanitizer in memory hwaddress dataflow scudo safe-stack; do
            rejected "$sanitizer" "-fsanitize=$sanitizer"
        done
        case $target in
        x86_64-*)
            unsupported numerical NumericalStabilitySanitizer -fsanitize=numerical
            refused gprof 'does not support -pg option on versions of OS X 10.9 and later' -pg
            ;;
        *) rejected numerical -fsanitize=numerical ;;
        esac
        ;;
    esac
    unsupported xray XRay -fxray-instrument
    unsupported memprof 'Memory profiling' -fmemory-profile
done
if [ -z "$only" ]; then
    wanted="profile profile-ir coverage"
    case $host_os in
    linux) wanted="$wanted leak leak-cxx freed leak-asan" ;;
    macos) wanted="$wanted leak leak-cxx freed realtime type minimal fuzzer fuzzer-cxx" ;;
    esac
    require_native "$passed" $wanted || failed=1
fi
exit $failed
