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
copy_tree "$install_source" "$install/lib"
llvm_source=${TONIC_LLVM_SOURCE:-$repo/llvm-project}
if [ -d "$llvm_source" ]; then
    sh "$repo/tools/stage-pieces.sh" "$repo" "$install/lib" "$llvm_source"
fi
hello_source=$repo/tests/programs/hello.c
programs=$here/programs
out=$scratch/out
mkdir -p "$out"
cache=$scratch/cache

count_builds() {
    grep -c ' build ' "$1" 2>/dev/null || true
}

count_builds_of() {
    _cb_trace=$1
    shift
    entries build "$_cb_trace" "$@" | grep -c . || true
}

expect_count() {
    if [ "$2" -ne "$3" ]; then
        echo "cache: $1: expected $3 lines of '$4', got $2" >&2
        cat "$5" >&2
        exit 1
    fi
}

entries() {
    _en_action=$1
    _en_trace=$2
    shift 2
    tr -d '\r' < "$_en_trace" | while IFS=' ' read -r _en_digest _en_found _en_directory _en_seconds; do
        [ "$_en_found" = "$_en_action" ] || continue
        for _en_name in "$@"; do
            if [ -f "$_en_directory/$_en_name" ]; then
                printf '%s\n' "$_en_directory"
                break
            fi
        done
    done | sort -u
}

expect_entries() {
    _ee_label=$1
    _ee_trace=$2
    _ee_builds=$3
    _ee_hits=$4
    shift 4
    entries build "$_ee_trace" "$@" > "$scratch/entries-built"
    entries hit "$_ee_trace" "$@" > "$scratch/entries-hit"
    _ee_built=$(grep -c . "$scratch/entries-built" || true)
    _ee_found=$(grep -Fvxc -f "$scratch/entries-built" "$scratch/entries-hit" || true)
    if [ "$_ee_built $_ee_found" != "$_ee_builds $_ee_hits" ]; then
        echo "cache: $_ee_label: built $_ee_built and reused $_ee_found of $*, expected $_ee_builds and $_ee_hits" >&2
        cat "$_ee_trace" >&2
        exit 1
    fi
}

expect_pieces() {
    _ep_label=$1
    shift
    expect_entries "$_ep_label" "$out/$_ep_label/trace" "$@"
}

entry_of() {
    _eo_found=$({ entries build "$out/$1/trace" "$2"; entries hit "$out/$1/trace" "$2"; } | sort -u)
    if [ "$(printf '%s\n' "$_eo_found" | grep -c .)" -ne 1 ]; then
        echo "cache: $1: expected one entry with $2, got: $_eo_found" >&2
        exit 1
    fi
    printf '%s\n' "$_eo_found"
}

cached_link() {
    _cl_label=$1
    shift
    mkdir -p "$out/$_cl_label"
    TONIC_GLOBAL_CACHE_DIR=$cache TONIC_CACHE_TRACE=1 "$tonic" "$@" -o "$out/$_cl_label/program.exe" 2> "$out/$_cl_label/trace" || {
        echo "cache: $_cl_label: the link failed" >&2
        cat "$out/$_cl_label/trace" >&2
        return 1
    }
}

same_program() {
    cmp "$out/$1/program.exe" "$out/$2/program.exe" || {
        echo "cache: $1 and $2 are different programs" >&2
        exit 1
    }
}

cold_links() {
    _co_label=$1
    _co_pieces=$2
    _co_names=$3
    shift 3
    _co_running=
    for _co_index in 1 2 3 4; do
        cached_link "$_co_label-$_co_index" "$@" &
        _co_running="$_co_running $!"
    done
    for _co_process in $_co_running; do
        wait "$_co_process" || exit 1
    done
    _co_builds=0
    for _co_index in 1 2 3 4; do
        _co_built=$(entries build "$out/$_co_label-$_co_index/trace" $_co_names | grep -c . || true)
        expect_pieces "$_co_label-$_co_index" "$_co_built" $((_co_pieces - _co_built)) $_co_names
        same_program "$_co_label-1" "$_co_label-$_co_index"
        _co_builds=$((_co_builds + _co_built))
    done
    if [ "$_co_builds" -ne "$_co_pieces" ]; then
        echo "cache: $_co_label: four links on a cold cache built $_co_builds pieces, expected $_co_pieces" >&2
        exit 1
    fi
    cached_link "$_co_label" "$@"
    expect_pieces "$_co_label" 0 "$_co_pieces" $_co_names
    same_program "$_co_label-1" "$_co_label"
    echo "$_co_label: four links at once on a cold cache built $_co_pieces pieces once, and a warm link reused them"
}

move_install() {
    # GitHub's runner can hold a new tonic.exe for minutes, and its folder cannot move until then. One script waits for it.
    if [ "$host_os" = windows ] && [ "${1:-}" != whole ]; then
        mkdir "$scratch/moved"
        cp "$tonic_source" "$scratch/moved/"
        set -- "$install/lib" "$scratch/moved/lib"
    else
        set -- "$install" "$scratch/moved"
    fi
    "$(command -v python3 || command -v python)" -B "$here/move.py" "$@" || exit 1
    install=$scratch/moved
    tonic=$install/$(basename "$tonic")
}

moved_link() {
    _ml_label=$1
    _ml_names=$2
    shift 2
    _ml_pieces=$({ entries build "$out/$_ml_label/trace" $_ml_names; entries hit "$out/$_ml_label/trace" $_ml_names; } | sort -u | grep -c .)
    cached_link "$_ml_label-moved" "$@"
    expect_pieces "$_ml_label-moved" 0 "$_ml_pieces" $_ml_names
    same_program "$_ml_label" "$_ml_label-moved"
    echo "$_ml_label: a moved install reuses its pieces"
}

check_no_cache() {
    _nc_target=$1
    _nc_source=$2
    _nc_cache=$scratch/no-cache/x
    mkdir -p "$out/no-cache"
    (
        export TONIC_GLOBAL_CACHE_DIR=$_nc_cache
        "$tonic" --version > /dev/null
        "$tonic" cc -target "$_nc_target" -### "$_nc_source" > /dev/null 2>&1
        "$tonic" cc -target "$_nc_target" -E "$_nc_source" -o "$out/no-cache/program.i"
        "$tonic" cc -target "$_nc_target" -S "$_nc_source" -o "$out/no-cache/program.s"
        "$tonic" cc -target "$_nc_target" -c "$_nc_source" -o "$out/no-cache/program.o"
        case $_nc_target in
        *-linux-*) "$tonic" cc -target "$_nc_target" -r "$out/no-cache/program.o" -o "$out/no-cache/program.r" ;;
        esac
    )
    if [ -e "$scratch/no-cache" ]; then
        echo "cache: $_nc_target: a command that builds no piece made the cache" >&2
        exit 1
    fi
}

check_unwritable_cache() {
    _uc_target=$1
    _uc_error=$2
    shift 2
    mkdir -p "$out/unwritable"
    : > "$scratch/file"
    if TONIC_GLOBAL_CACHE_DIR=$scratch/file "$tonic" cc -target "$_uc_target" "$@" -o "$out/unwritable/program.exe" 2> "$out/unwritable/trace"; then
        echo "cache: $_uc_target: a link with a file for a cache succeeded" >&2
        exit 1
    fi
    for _uc_text in "$_uc_target: $_uc_error" "$(basename "$scratch")" TONIC_GLOBAL_CACHE_DIR; do
        grep -Fq "$_uc_text" "$out/unwritable/trace" || {
            echo "cache: the error for a cache that is a file does not say '$_uc_text':" >&2
            cat "$out/unwritable/trace" >&2
            exit 1
        }
    done
    echo "$_uc_target: a cache that is a file: $(cat "$out/unwritable/trace")"
}
