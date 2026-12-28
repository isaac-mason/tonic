#!/usr/bin/env bash
set -euo pipefail

host=$1
directory=$2
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
row=$(awk -v host="$host" '$1 == host { $1 = ""; print }' "${LLVM_LIST:-$here/../llvm.txt}")
read -r digest run extra <<< "$row"
if ! [[ $digest =~ ^[0-9a-f]{64}$ && $run =~ ^[0-9]+$ ]] || [ -n "$extra" ] || [ "$(wc -l <<< "$row")" -ne 1 ]; then
    echo "stored-llvm: .github/llvm.txt has no single LLVM for $host" >&2
    exit 1
fi
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
name=llvm-release-$host
if [ "$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$run" -q .conclusion)" != success ]; then
    echo "stored-llvm: run $run did not build the same LLVM twice" >&2
    exit 1
fi
id=$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$run/artifacts?name=$name" -q '[.artifacts[] | select(.expired | not)][0].id // empty')
if [ -z "$id" ]; then
    echo "stored-llvm: run $run no longer holds $name; start llvm.yml and name its run in .github/llvm.txt" >&2
    exit 1
fi
gh api "repos/$GITHUB_REPOSITORY/actions/artifacts/$id/zip" > "$scratch/artifact.zip"
(cd "$scratch" && cmake -E tar xf artifact.zip && rm artifact.zip)
actual=$({ sha256sum 2> /dev/null || shasum -a 256; } < "$scratch/$name.tar" | cut -d' ' -f1)
if [ "$actual" != "$digest" ]; then
    echo "stored-llvm: $name of run $run is $actual, pinned $digest" >&2
    exit 1
fi
rm -rf "$directory"
mkdir -p "$directory"
tar -xf "$scratch/$name.tar" -C "$directory"
echo "$name of run $run is $digest"
