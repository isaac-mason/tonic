#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/tools/fetch.sh"
build=${TONIC_BUILD:-$root/build}
trees=$build/upstream/glibc-packages
command -v bsdtar > /dev/null || {
    echo "update_glibc_symbols: bsdtar is required to unpack deb and rpm packages" >&2
    exit 1
}

mkdir -p "$trees"
for tree in "$trees"/*; do
    [ -d "$tree" ] || continue
    grep -q "^${tree##*/} " "$root/tools/glibc-packages.txt" || rm -rf "$tree"
done
while read -r name sha256 url; do
    case $url in
    *.rpm) file=glibc-package-$name.rpm ;;
    *) file=glibc-package-$name.deb ;;
    esac
    fetch_archive "$file" "$sha256" "$url"
    tree=$trees/$name
    [ "$(cat "$tree/.sha256" 2> /dev/null || true)" = "$sha256" ] && continue
    rm -rf "$tree"
    mkdir -p "$tree"
    case $file in
    *.rpm) bsdtar -xf "$archive" -C "$tree" --include '*.so*' ;;
    *)
        bsdtar -xf "$archive" -C "$tree"
        bsdtar -xf "$tree"/data.tar.* -C "$tree" --include '*.so*'
        rm -f "$tree"/*.tar.*
        ;;
    esac
    printf '%s\n' "$sha256" > "$tree/.sha256"
done < "$root/tools/glibc-packages.txt"

cmake -S "$root/tools" -B "$build/tools" -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build "$build/tools" --target update_glibc_symbols > /dev/null
"$build/tools/update_glibc_symbols" "$trees" "$root"
