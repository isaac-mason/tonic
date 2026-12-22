#!/usr/bin/env bash
set -euo pipefail

host=$1
output=$2
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
python=$(command -v python3 || command -v python)

case $host in
*-macos)
    set -- "$CLANG_RUN_ID" .github/workflows/clang.yml "$output" clang-aarch64-macos clang-x86_64-macos
    ;;
x86_64-windows)
    set -- "$WINDOWS_CLANG_RUN_ID" .github/workflows/clang-windows.yml "$output" clang-x86_64-windows
    ;;
aarch64-windows | *-linux)
    echo "$host is measured against LLVM's own release archive"
    exit 0
    ;;
*)
    echo "verify-reference: unknown host $host" >&2
    exit 2
    ;;
esac
"$python" -B "$here/provenance.py" ${PRACTICE:-} verify-run "$@"
