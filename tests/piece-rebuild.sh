#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <tonic built from this checkout>" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
. "$here/host.sh"
name=$(basename "$1")
python=$(command -v python3 || command -v python)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/tonic-piece-rebuild.XXXXXX")
scratch=$(cd "$scratch" && pwd)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM

(cd "$scratch" && cmake "-DSOURCE=$repo" -DOUTPUT=identity.cpp -P "$repo/cmake/PieceIdentity.cmake")
identity=$(sed 's/.*"\(.*\)".*/\1/' "$scratch/identity.cpp")
[ "${#identity}" -eq 64 ]

mkdir "$scratch/install"
copy_tree "$(dirname "$1")/lib" "$scratch/install/lib"
tonic=$scratch/install/$name
cp "$1" "$tonic"
export TONIC_GLOBAL_CACHE_DIR=$scratch/cache
export TONIC_CACHE_TRACE=1

link_all() {
    : > "$scratch/$1.trace"
    while read -r label language target program flags; do
        # shellcheck disable=SC2086
        "$tonic" "$language" -target "$target" "$here/programs/$program" $flags -o "$scratch/$label.exe" 2>> "$scratch/$1.trace" || {
            echo "piece-rebuild: $1: $label did not link" >&2
            cat "$scratch/$1.trace" >&2
            exit 1
        }
    done <<'LINKS'
musl c++ x86_64-linux-musl cxx.cpp -dynamic
glibc cc aarch64-linux-gnu hello.c
mingw cc x86_64-windows-gnu hello.c
ubsan cc x86_64-linux-musl ubsan.c -fsanitize=undefined -dynamic
LINKS
    awk '$2 == "hit" || $2 == "build" { print $1 }' "$scratch/$1.trace" | LC_ALL=C sort -u > "$scratch/$1.digests"
}

builds() {
    grep -c ' build ' "$scratch/$1.trace" || true
}

link_all cold
link_all warm
if [ "$(builds cold)" -eq 0 ] || [ "$(builds warm)" -ne 0 ]; then
    echo "piece-rebuild: the unchanged compiler does not reuse its pieces" >&2
    cat "$scratch/warm.trace" >&2
    exit 1
fi

changed=$scratch/install/changed-$name
"$python" - "$tonic" "$identity" "$changed" <<'EOP'
import os
import sys

path, identity, changed = sys.argv[1], sys.argv[2].encode(), sys.argv[3]
with open(path, "rb") as file:
    contents = file.read()
if identity not in contents:
    sys.exit("piece-rebuild: the compiler does not carry the identity of its sources")
with open(changed, "wb") as file:
    file.write(contents.replace(identity, identity[::-1]))
os.chmod(changed, 0o755)
EOP
tonic=$changed
if [ "$host_os" = macos ]; then
    codesign --force --sign - "$tonic" 2> "$scratch/codesign" || {
        cat "$scratch/codesign" >&2
        exit 1
    }
fi

link_all changed
LC_ALL=C comm -12 "$scratch/cold.digests" "$scratch/changed.digests" > "$scratch/reused"
if [ -s "$scratch/reused" ]; then
    echo "piece-rebuild: another compiler reused pieces of the first" >&2
    grep -F -f "$scratch/reused" "$scratch/changed.trace" >&2
    exit 1
fi
if [ "$(wc -l < "$scratch/cold.digests")" -ne "$(wc -l < "$scratch/changed.digests")" ]; then
    echo "piece-rebuild: another compiler used a different number of pieces" >&2
    exit 1
fi
echo "piece-rebuild: PASS"
