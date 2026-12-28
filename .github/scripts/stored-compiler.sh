#!/usr/bin/env bash
set -euo pipefail

host=aarch64-linux
output=$1
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
. "$root/tools/fetch.sh"
row=$(awk '$1 == "compiler" { $1 = ""; print }' "${LLVM_LIST:-$root/.github/llvm.txt}")
read -r digest version extra <<< "$row"
if ! [[ $digest =~ ^[0-9a-f]{64}$ && $version =~ ^[0-9][0-9a-z.-]*$ ]] || [ -n "$extra" ] || [ "$(wc -l <<< "$row")" -ne 1 ]; then
    echo "stored-compiler: .github/llvm.txt has no single compiler" >&2
    exit 1
fi
name=tonic-$host-$version
fetch_archive "$name.tar.xz" "$digest" "https://github.com/$GITHUB_REPOSITORY/releases/download/v$version/$name.tar.xz"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
tar -xf "$archive" -C "$scratch"
rm -rf "$output"
mkdir -p "$(dirname "$output")"
mv "$scratch/$name" "$output"
echo "$name, $digest"
