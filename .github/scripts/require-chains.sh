#!/usr/bin/env bash
set -uo pipefail

status=0
for entry in "macOS:$RESULT_MAC" "Linux and Windows:$RESULT_HOST"; do
    result=${entry#*:}
    if [ "$result" != success ]; then
        echo "a ${entry%%:*} chain did not succeed: ${result:-missing}" | tee -a "$GITHUB_STEP_SUMMARY"
        status=1
    fi
done
for host in aarch64-macos x86_64-macos aarch64-linux x86_64-linux aarch64-windows x86_64-windows; do
    if [ ! -d "results/results-$host" ]; then
        echo "missing results from $host" | tee -a "$GITHUB_STEP_SUMMARY"
        status=1
    fi
done
exit $status
