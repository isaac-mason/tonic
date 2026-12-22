#!/usr/bin/env bash
set -euo pipefail

echo "### Bootstrap on $1"
echo
echo 'Seconds since the start of ./bootstrap, per ninja step count (the LLVM build has the largest):'
echo '```'
awk '
    match($0, /\[[0-9]+\/[0-9]+\]/) {
        total = substr($0, RSTART, RLENGTH); sub(/.*\//, "", total); sub(/\]/, "", total)
        if (!(total in first)) first[total] = $1
        last[total] = $1
    }
    END { for (total in first) printf "%s steps: from %ss to %ss\n", total, first[total], last[total] }
' bootstrap.log | sort -n
echo '```'
echo
echo "Lowest free disk (KiB) seen: $(sort -n disk.log | sed -n 1p)"
echo
echo 'Last log lines:'
echo '```'
tail -n 8 bootstrap.log
echo '```'
