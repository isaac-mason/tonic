#!/usr/bin/env bash
set -euo pipefail

host=$1
raw=$2
metadata=$3
version=${4:-0.0.1}
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
python=$(command -v python3 || command -v python)

"$python" -B "$here/provenance.py" check-raw "$host" "$metadata"
rm -rf dist/tree
mkdir -p dist/tree
tar -xf "$raw" -C dist/tree
./package "$host" "$version" dist/tree
out=${TONIC_BUILD:-$PWD/build}/package
case $host in
*-windows) exe=tonic.exe archive=$out/tonic-$host-$version.zip ;;
*) exe=tonic archive=$out/tonic-$host-$version.tar.xz ;;
esac
"$python" -B "$here/provenance.py" write-manifest "$host" "dist/tree/$exe" "$archive" "$out/tonic-$host.build.json"
