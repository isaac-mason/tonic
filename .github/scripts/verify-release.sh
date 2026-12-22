#!/usr/bin/env bash
set -euo pipefail

host=$1
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
python=$(command -v python3 || command -v python)

shopt -s nullglob
archives=(dist/tonic-"$host"-*.tar.xz dist/tonic-"$host"-*.zip)
if [ "${#archives[@]}" -ne 1 ]; then
    echo "verify: found ${#archives[@]} release archives for $host" >&2
    exit 1
fi
archive=$PWD/${archives[0]}
rm -rf dist/tree
mkdir -p dist/tree
(cd dist/tree && cmake -E tar xf "$archive")
exe=tonic
case $host in *-windows) exe=tonic.exe ;; esac
compilers=(dist/tree/*/"$exe")
if [ "${#compilers[@]}" -ne 1 ]; then
    echo "verify: found ${#compilers[@]} compilers in $archive" >&2
    exit 1
fi
"$python" -B "$here/provenance.py" check-manifest "$host" "${compilers[0]}" "$archive" "dist/tonic-$host.build.json"
echo "archive=$archive" >> "$GITHUB_OUTPUT"
echo "tonic=$PWD/${compilers[0]}" >> "$GITHUB_OUTPUT"
