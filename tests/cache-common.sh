#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
    echo "usage: $0 <tonic> <install lib dir>" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
. "$here/host.sh"

tonic_source=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
install_source=$(cd "$2" && pwd)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/tonic-cache-common.XXXXXX")
scratch=$(cd "$scratch" && pwd)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM

install=$scratch/install
mkdir -p "$install"
tonic=$install/$(basename "$tonic_source")
cp "$tonic_source" "$tonic"
cp -R "$install_source" "$install/lib"
llvm_source=${TONIC_LLVM_SOURCE:-$repo/llvm-project}
if [ -d "$llvm_source" ]; then
    sh "$repo/tools/stage-pieces.sh" "$repo" "$install/lib" "$llvm_source"
fi
hello_source=$repo/tests/programs/hello.c
programs=$here/programs
llvm_bin=${TONIC_LLVM_BIN:-$repo/build/stage1/llvm/bin}
out=$scratch/out
mkdir -p "$out"
unwritable=$scratch/unwritable-cache
unwritable_stderr=$scratch/unwritable-cache.stderr

count_builds() {
    grep -c ' build ' "$1" 2>/dev/null || true
}

count_hits() {
    grep -c ' hit ' "$1" 2>/dev/null || true
}

count_action_of() {
    _cao_action=$1
    _cao_trace=$2
    shift 2
    _cao_total=0
    tr -d '\r' < "$_cao_trace" > "$scratch/trace-lines"
    while IFS=' ' read -r _cao_digest _cao_action_got _cao_dir _cao_rest || [ -n "${_cao_digest:-}" ]; do
        [ "$_cao_action_got" = "$_cao_action" ] || continue
        for _cao_name in "$@"; do
            if [ -f "$_cao_dir/$_cao_name" ]; then
                _cao_total=$((_cao_total + 1))
                break
            fi
        done
    done < "$scratch/trace-lines"
    printf '%s\n' "$_cao_total"
}

count_builds_of() {
    _cbo_trace=$1
    shift
    count_action_of build "$_cbo_trace" "$@"
}

count_hits_of() {
    _cho_trace=$1
    shift
    count_action_of hit "$_cho_trace" "$@"
}

expect_count() {
    if [ "$2" -ne "$3" ]; then
        echo "cache: $1: expected $3 lines of '$4', got $2" >&2
        cat "$5" >&2
        exit 1
    fi
}

check_lazy_commands() {
    _lazy_target=$1
    _lazy_source=$2
    _lazy_bad=/nonexistent/x
    if [ -e "$_lazy_bad" ]; then
        echo "cache: $_lazy_bad unexpectedly exists" >&2
        exit 1
    fi
    _lazy_out=$scratch/lazy
    rm -rf "$_lazy_out"
    mkdir -p "$_lazy_out"
    TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" --version >/dev/null
    TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target "$_lazy_target" -### "$_lazy_source" >/dev/null 2>"$_lazy_out/hash.txt"
    TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target "$_lazy_target" -E "$_lazy_source" -o "$_lazy_out/hello.i"
    TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target "$_lazy_target" -S "$_lazy_source" -o "$_lazy_out/hello.s"
    TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target "$_lazy_target" -c "$_lazy_source" -o "$_lazy_out/hello.o"
    TONIC_GLOBAL_CACHE_DIR=$_lazy_bad "$tonic" cc -target "$_lazy_target" -r "$_lazy_out/hello.o" -o "$_lazy_out/hello.r"
    if [ -e "$_lazy_bad" ]; then
        echo "cache: cache path $_lazy_bad was created" >&2
        exit 1
    fi
}

check_unwritable_cache() {
    _unwritable_piece=$1
    _unwritable_target=$2
    _unwritable_source=$3
    rm -f "$unwritable"
    : >"$unwritable"
    _unwritable_out=$scratch/unwritable-out
    rm -rf "$_unwritable_out"
    mkdir -p "$_unwritable_out"
    if TONIC_GLOBAL_CACHE_DIR=$unwritable "$tonic" cc -target "$_unwritable_target" "$_unwritable_source" \
        -o "$_unwritable_out/hello" >"$_unwritable_out/stdout" 2>"$unwritable_stderr"; then
        echo "cache: link with unwritable cache root succeeded" >&2
        exit 1
    fi
    for _unwritable_needed in "$_unwritable_piece" "$unwritable" TONIC_GLOBAL_CACHE_DIR "$_unwritable_target"; do
        if ! grep -F -q "$_unwritable_needed" "$unwritable_stderr"; then
            echo "cache: unwritable cache error missing '$_unwritable_needed':" >&2
            cat "$unwritable_stderr" >&2
            exit 1
        fi
    done
}
