#!/usr/bin/env bash
set -euo pipefail

builder=$1
seed=$2
mode=${3:---tools}
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../.." && pwd)
. "$root/tools/llvm_tools.sh"

name=llvm-$builder
suffix=
case $builder in
*-windows) name=llvm-cross-$builder suffix=.exe ;;
x86_64-macos) name=llvm-cross-$builder ;;
esac
wanted=$(llvm_tools "$builder")
if [ "$mode" = --profile-tools ]; then wanted="$wanted llvm-profdata"; fi
members=()
for tool in $wanted; do members+=("./bin/$tool$suffix"); done

build() {
    echo "The practice seed has no $1, so the tools are built here."
    exec "$root/tests/native-tools.sh" "$mode"
}
if [ -n "${PRACTICE:-}" ] && ! grep -Fq "\"$name\":" "$seed"; then
    build "$name for this LLVM"
fi
status=0
"$here/prebuilt.sh" --seed "$seed" "$name" "$TONIC_BUILD/stage1/llvm" "${members[@]}" || status=$?
if [ "$status" = 3 ] && [ -n "${PRACTICE:-}" ]; then
    build "tools in its $name"
fi
exit "$status"
