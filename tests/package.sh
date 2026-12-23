#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/tonic-package.XXXXXX")
trap 'rm -rf "$work"' EXIT
export TONIC_BUILD="$work/build"
mkdir "$work/bin"

fail() {
    echo "package: $*" >&2
    exit 1
}

for host in x86_64-linux x86_64-windows; do
    case $host in
    *-windows) tool=zip extension=.exe archive=$work/build/package/tonic-$host-1.zip ;;
    *) tool=tar extension= archive=$work/build/package/tonic-$host-1.tar.xz ;;
    esac
    input=$work/input-$host
    mkdir -p "$input/lib"
    echo header > "$input/lib/header.h"
    for name in tonic clang-scan-deps $(tr -d '\r' < "$root/cmake/linker-names.txt"); do : > "$input/$name$extension"; done
    "$root/package" "$host" 1 "$input" > /dev/null || fail "$host: no archive"
    mkdir "$work/$host"
    (cd "$work/$host" && cmake -E tar xf "$archive")
    cmp "$input/lib/header.h" "$work/$host/tonic-$host-1/lib/header.h" || fail "$host: the archive has another lib/header.h"
    (cd "$work/build/package" && cmake -E sha256sum "${archive##*/}") | cmp - "$archive.sha256" || fail "$host: wrong checksum"
    for failing in "$tool" xz find 'find in the list' sort; do
        if [ "$failing" = xz ] && [ "$tool" = zip ]; then continue; fi
        name=${failing%% *}
        case $failing in
        *list) stub='[ $# = 1 ]' ;;
        *) stub='[ "$1" != --version ]' ;;
        esac
        printf '#!/bin/sh\n%s || exec "%s" "$@"\necho "$1"\nexit 3\n' "$stub" "$(command -v "$name")" > "$work/bin/$name"
        chmod +x "$work/bin/$name"
        if PATH="$work/bin:$PATH" "$root/package" "$host" 1 "$input" > /dev/null 2>&1; then fail "$host: succeeded although $failing failed"; fi
        [ ! -e "$archive.sha256" ] || fail "$host: wrote a checksum although $failing failed"
        rm "$work/bin/$name"
        "$root/package" "$host" 1 "$input" > /dev/null
    done
done
echo "package: PASS"
