#!/usr/bin/env bash
set -euo pipefail

if [ $# -ne 3 ]; then
    echo "usage: tests/cache-programs.sh TONIC LLVM_SOURCES BUILD" >&2
    exit 2
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
. "$here/host.sh"
python=$(command -v python3 || command -v python)
extension=
case $host_os in
linux) target=$host_arch-linux-musl ;;
macos) target=$host_arch-macos ;;
windows) target=$host_arch-windows-gnu extension=.exe ;;
*)
    echo "cache-programs: unsupported host $host_os" >&2
    exit 1
    ;;
esac

"$here/upstream/tools/build.sh" "$1" "$2" "$3" cache-test piece-runner >&2
failed=0
run() {
    local name=$1
    shift
    if "$python" -B "$@" >&2; then
        echo "$target $name passed"
    else
        echo "$target $name failed"
        failed=1
    fi
}
run cache "$here/cache.py" "$3/bin/cache-test$extension"
run pieces "$here/pieces.py" "$3/bin/piece-runner$extension"
run pieces-tonic "$here/pieces.py" "$3/bin/piece-runner$extension" --tonic "$1"
"$here/shared-cxx.sh" "$1" "$3/bin/piece-runner$extension" "$3/shared-cxx" >&2 || failed=1
if [ "$host_os" = linux ] && [ "$host_arch" = x86_64 ]; then
    "$here/shared-cxx/mixed.sh" "$1" "$3/mixed" >&2 || failed=1
fi
exit $failed
