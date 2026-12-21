#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
tonic=$1
export TONIC_EXECUTABLE=$tonic
results=$2
strict=0
if [ "${3:-}" = --strict ]; then strict=1; fi
if [ "$strict" = 1 ]; then
    rm -f "$results/update.log" "$results/update.exit" "$results/update.json"
    . "$root/tests/host.sh"
    host=$host_arch-$host_os
    test "$host" = "${TONIC_BAR_HOST:-$host}"
    mkdir -p "$results"
    printf '%s\n' "$host" > "$results/host"
    digest "$tonic" > "$results/tonic.sha256"
fi
exit_code=0
./update --check > "$results/update.log" 2>&1 || exit_code=$?
printf '%s\n' "$exit_code" > "$results/update.exit"

if [ "$exit_code" != 0 ]; then
    for component in llvm glibc musl mingw linux macos zlib zstd sqlite box2d; do
        grep -Eq "^(ok|differs|failed): $component$" "$results/update.log" && continue
        printf '\nChecking %s separately\n' "$component" >> "$results/update.log"
        ./update --check "$component" >> "$results/update.log" 2>&1 ||
            printf 'failed: %s\n' "$component" >> "$results/update.log"
    done
fi
if [ "$strict" = 1 ]; then
    case $(uname -s) in
        MINGW* | MSYS* | CYGWIN*) python=python ;;
        *) python=python3 ;;
    esac
    exec "$python" -B "$root/tests/bar/update.py" "$results" --bind
fi
