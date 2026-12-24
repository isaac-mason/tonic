#!/usr/bin/env bash
set -euo pipefail

practice=
suffix=
if [ "$1" = --practice ]; then
    practice=--practice
    suffix=-practice
    shift
fi
host=$1
raw=$2
metadata=$3
version=${4:-0.1.0-alpha.1}$suffix
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
python=$(command -v python3 || command -v python)

"$python" -B "$here/provenance.py" $practice check-raw "$host" "$metadata"
rm -rf dist/tree
mkdir -p dist/tree
tar -xf "$raw" -C dist/tree
./package "$host" "$version" dist/tree
out=${TONIC_BUILD:-$PWD/build}/package
case $host in
*-windows) exe=tonic.exe archive=$out/tonic-$host-$version.zip ;;
*) exe=tonic archive=$out/tonic-$host-$version.tar.xz ;;
esac
"$python" -B "$here/provenance.py" $practice write-manifest "$host" "$metadata" "dist/tree/$exe" "$archive" "$out/tonic-$host$suffix.build.json"
