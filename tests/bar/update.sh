#!/bin/sh
set -eu

export TONIC_EXECUTABLE=$1
results=$2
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
