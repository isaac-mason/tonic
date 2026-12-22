#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

export TONIC_GLOBAL_CACHE_DIR=$scratch/cache
export TONIC_CACHE_TRACE=1

link() {
    "$tonic" cc -target "$target" "-fsanitize=$sanitizer" "$programs/$sanitizer_program" -o "$out/$label" 2> "$scratch/$label-$1.trace" || {
        echo "cache-link-inputs: $label: the $1 link failed" >&2
        cat "$scratch/$label-$1.trace" >&2
        exit 1
    }
}

rebuilds() {
    label=$1
    target=$2
    sanitizer=$3
    sanitizer_program=$4
    piece=$5
    input=$6
    link cold
    link warm
    expect_count "$label warm builds" "$(count_builds "$scratch/$label-warm.trace")" 0 build "$scratch/$label-warm.trace"
    case $input in
    *.tbd)
        sed '$d' "$input" > "$scratch/input"
        printf '%s\n' '# changed' ... >> "$scratch/input"
        ;;
    *)
        cat "$input" > "$scratch/input"
        echo 'int tonic_changed_startup = 1;' >> "$scratch/input"
        ;;
    esac
    cat "$scratch/input" > "$input"
    link changed
    expect_count "$label rebuilds of $piece" "$(count_builds_of "$scratch/$label-changed.trace" "$piece")" 1 build "$scratch/$label-changed.trace"
    echo "$label: a change to ${input##*/} rebuilds $piece"
}

rebuilds asan-dylib aarch64-macos address asan.c libclang_rt.asan_osx_dynamic.dylib "$install/lib/libc/darwin/libSystem.tbd"
rebuilds tsan-dylib aarch64-macos thread tsan.c libclang_rt.tsan_osx_dynamic.dylib "$install/lib/libc/darwin/libSystem.tbd"
rebuilds asan-dll x86_64-windows-gnu address asan.c libclang_rt.asan_dynamic-x86_64.dll "$install/lib/libc/mingw/crt/crtdll.c"
echo "cache-link-inputs: PASS"
