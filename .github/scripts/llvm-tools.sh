#!/usr/bin/env bash
set -euo pipefail

builder=$1
seed=$2
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../.." && pwd)
name=llvm-$builder

case $builder in
*-windows) exec "$root/tests/native-tools.sh" --tools ;;
esac
if [ -n "${PRACTICE:-}" ] && ! grep -Fq "\"$name\":" "$seed"; then
    echo "The practice seed has no $name for this LLVM, so its tools are built here."
    exec "$root/tests/native-tools.sh" --tools
fi
mac_tools=
case $builder in *-macos) mac_tools="./bin/llvm-libtool-darwin ./bin/llvm-nm" ;; esac
"$here/prebuilt.sh" --seed "$seed" "$name" "$TONIC_BUILD/stage1/llvm" \
    ./bin/llvm-tblgen ./bin/clang-tblgen ./bin/llvm-ar ./bin/llvm-ranlib ./bin/llvm-rc $mac_tools
