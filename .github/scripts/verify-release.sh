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
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
python=$(command -v python3 || command -v python)

shopt -s nullglob
archives=(dist/tonic-"$host"-*.tar.xz dist/tonic-"$host"-*.zip)
if [ "${#archives[@]}" -ne 1 ]; then
    echo "verify: found ${#archives[@]} release archives for $host" >&2
    exit 1
fi
archive=$PWD/${archives[0]}
manifest=dist/tonic-$host$suffix.build.json
if [ -z "$practice" ]; then
    case ${archives[0]} in
    *-practice*)
        echo "verify: ${archives[0]} is a practice build, not a release" >&2
        exit 1
        ;;
    esac
fi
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
root=$(cd "$here/../.." && pwd)
tree=${compilers[0]%/*}
licences=$(sh "$root/tools/licence_files.sh")
missing=
for licence in $licences; do
    if [ ! -s "$tree/$licence" ]; then
        echo "verify: $archive has no $licence" >&2
        missing=1
    elif [ -f "$root/$licence" ] && ! cmp <(tr -d '\r' < "$root/$licence") <(tr -d '\r' < "$tree/$licence"); then
        echo "verify: $licence in $archive is not the one in this checkout" >&2
        missing=1
    fi
done
[ -z "$missing" ] || exit 1
"$python" -B "$here/provenance.py" $practice check-manifest "$host" "${compilers[0]}" "$archive" "$manifest"
echo "archive=$archive" >> "$GITHUB_OUTPUT"
echo "tonic=$PWD/${compilers[0]}" >> "$GITHUB_OUTPUT"
