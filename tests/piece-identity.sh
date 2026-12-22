#!/bin/sh
set -eu

if [ "$#" -gt 1 ]; then
    echo "usage: $0 [tonic built from this checkout]" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/tonic-piece-identity.XXXXXX")
trap 'rm -rf "$scratch"' EXIT HUP INT TERM

identity() {
    (
        cd "$scratch"
        cmake "-DSOURCE=$1" -DOUTPUT=identity.cpp -P "$repo/cmake/PieceIdentity.cmake"
        sed 's/.*"\(.*\)".*/\1/' identity.cpp
    )
}

tree=$scratch/tree
mkdir -p "$tree/tools"
cp "$repo/CMakeLists.txt" "$tree/"
cp -R "$repo/src" "$tree/src"
cp -R "$repo/tools/pieces" "$tree/tools/pieces"
original=$(identity "$tree")
[ "${#original}" -eq 64 ]

files=$(cd "$tree" && find src CMakeLists.txt -type f)
for file in $files; do
    cp "$tree/$file" "$scratch/saved"
    echo >> "$tree/$file"
    if [ "$(identity "$tree")" = "$original" ]; then
        echo "piece-identity: $file does not change the identity" >&2
        exit 1
    fi
    cp "$scratch/saved" "$tree/$file"
done
[ "$(identity "$tree")" = "$original" ]

mkdir -p "$tree/patches/cross"
echo change > "$tree/patches/cross/a.patch"
[ "$(identity "$tree")" != "$original" ]
rm -r "$tree/patches"
mv "$tree/src/driver.cpp" "$tree/src/renamed.cpp"
[ "$(identity "$tree")" != "$original" ]
mv "$tree/src/renamed.cpp" "$tree/src/driver.cpp"
awk '{ printf "%s\r\n", $0 }' "$repo/src/driver.cpp" > "$tree/src/driver.cpp"
[ "$(identity "$tree")" = "$original" ]

if [ "$#" -eq 1 ] && ! grep -Fqa "$(identity "$repo")" "$1"; then
    echo "piece-identity: $1 does not carry the identity of its sources" >&2
    exit 1
fi
echo "piece-identity: PASS"
