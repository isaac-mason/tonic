#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <tonic>" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
hello=$here/programs/hello.c
scratch=$(mktemp -d "${TMPDIR:-/tmp}/tonic-cache-use.XXXXXX")
scratch=$(cd "$scratch" && pwd)
trap 'chmod -R u+w "$scratch"; rm -rf "$scratch"' EXIT HUP INT TERM
export TONIC_GLOBAL_CACHE_DIR=$scratch/cache
export TONIC_CACHE_TRACE=1
status=0

fail() {
    echo "cache-use: $*" >&2
    status=1
}

link() {
    mkdir -p "$(dirname "$2")"
    "$tonic" cc -target "$1" "$hello" -o "$2" 2> "$2.trace"
}

must_link() {
    link "$1" "$2" || {
        echo "cache-use: $1: the link failed" >&2
        cat "$2.trace" >&2
        exit 1
    }
}

age() {
    python3 - "$@" <<'PY'
import os
import sys
import time

moment = time.time() - float(sys.argv[1]) * 86400
for path in sys.argv[2:]:
    os.utime(path, (moment, moment))
PY
}

targets="x86_64-windows-gnu aarch64-linux-gnu aarch64-macos"
for target in $targets; do
    must_link "$target" "$scratch/first/$target.exe"
done

for target in $targets; do
    (
        ulimit -n 20
        link "$target" "$scratch/few/$target.exe"
    ) || {
        fail "a warm $target link needs more than 20 open files"
        cat "$scratch/few/$target.exe.trace" >&2
        continue
    }
    cmp "$scratch/first/$target.exe" "$scratch/few/$target.exe" || fail "$target: different output with few open files"
done

part=$(printf '%0100d' 0)
(
    export TONIC_GLOBAL_CACHE_DIR="$scratch/$part/$part/$part"
    link aarch64-macos "$scratch/long/program"
) || {
    fail "a cache folder with a long name cannot be used"
    cat "$scratch/long/program.trace" >&2
}

mkdir "$scratch/empty"
(
    cd "$scratch/empty"
    export TONIC_GLOBAL_CACHE_DIR= XDG_CACHE_HOME="$scratch/home" LOCALAPPDATA="$scratch/home"
    link aarch64-macos "$scratch/home/program"
) || {
    fail "an empty TONIC_GLOBAL_CACHE_DIR stops a link"
    cat "$scratch/home/program.trace" >&2
}
[ -d "$scratch/home/tonic/h" ] && [ -z "$(ls -A "$scratch/empty")" ] || fail "an empty TONIC_GLOBAL_CACHE_DIR is the working directory"

rm -rf "$scratch/cache/tmp"
chmod -R a-w "$scratch/cache"
writable=0
if (: > "$scratch/cache/h/probe") 2> /dev/null; then
    writable=1
    rm -f "$scratch/cache/h/probe"
fi
for target in $targets; do
    link "$target" "$scratch/readonly/$target.exe" || {
        fail "$target: a complete read-only cache cannot be used"
        cat "$scratch/readonly/$target.exe.trace" >&2
        continue
    }
    cmp "$scratch/first/$target.exe" "$scratch/readonly/$target.exe" || fail "$target: different output from a read-only cache"
done
if [ "$writable" = 0 ]; then
    if link x86_64-macos "$scratch/missing"; then
        fail "a read-only cache without the piece linked"
    fi
    for text in x86_64-macos "$scratch/cache/h/" 'for writing' TONIC_GLOBAL_CACHE_DIR; do
        grep -Fq "$text" "$scratch/missing.trace" || {
            fail "the read-only error does not name $text"
            cat "$scratch/missing.trace" >&2
        }
    done
else
    echo "cache-use: SKIPPED on $host_os: a read-only cache without the piece, because this user can still write to the cache"
fi
chmod -R u+w "$scratch/cache"

TONIC_GLOBAL_CACHE_DIR=$scratch/pruned
export TONIC_GLOBAL_CACHE_DIR
cache=$TONIC_GLOBAL_CACHE_DIR
must_link aarch64-macos "$scratch/used"
ls "$cache/h" "$cache/o" > "$scratch/used.names"
must_link x86_64-macos "$scratch/unused"
orphan=$cache/o/00112233445566778899aabbccddeeff
mkdir -p "$orphan" "$cache/o/mine" "$cache/tmp/mine" "$cache/tmp/tmp-dead/obj" "$cache/tmp/tmp-live"
echo object > "$cache/tmp/tmp-dead/obj/a.o"
echo library > "$orphan/liba.a"
age 40 "$cache"/h/* "$cache"/o/* "$cache/tmp/mine" "$cache/tmp/tmp-dead"

must_link aarch64-macos "$scratch/refreshed/used"
[ -d "$orphan" ] && [ -d "$cache/tmp/tmp-dead" ] || fail "the cache was pruned before a week had passed"
[ -f "$cache/prune.timestamp" ] || fail "no pruning time was recorded"
if [ -f "$cache/prune.timestamp" ]; then
    age 8 "$cache/prune.timestamp"
fi
must_link aarch64-macos "$scratch/pruned-link/used"
if grep -q ' build ' "$scratch/pruned-link/used.trace"; then
    fail "a piece in use was pruned"
fi
[ ! -e "$cache/tmp/tmp-dead" ] || fail "a killed build's directory was not removed"
[ ! -e "$orphan" ] || fail "an output that no manifest names was not removed"
[ -d "$cache/tmp/tmp-live" ] || fail "a running build's directory was removed"
[ -d "$cache/o/mine" ] && [ -d "$cache/tmp/mine" ] || fail "a directory that is not tonic's was removed"
rm -rf "$cache/o/mine"
ls "$cache/h" "$cache/o" > "$scratch/pruned.names"
cmp "$scratch/used.names" "$scratch/pruned.names" || fail "the pruned cache does not hold exactly the pieces in use"
must_link x86_64-macos "$scratch/again/unused"
cmp "$scratch/unused" "$scratch/again/unused" || fail "a pruned piece was rebuilt differently"

[ "$status" -ne 0 ] || echo "cache-use: PASS"
exit "$status"
