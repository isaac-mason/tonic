#!/usr/bin/env bash
. "$(dirname "$0")/common.sh"
sh "$wide/thinlto-stack.sh" "$TONIC" aarch64-linux-gnu 2>&1 | tee "$W/results/thinlto-stack.txt"
exec bash "$wide/run.sh" "$@"
