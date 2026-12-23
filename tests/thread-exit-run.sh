#!/bin/sh
set -eu
ulimit -c 0
failed=0
for program in cpp c plugin; do
    for action in exit cancel; do
        status=0
        timeout 10 "./$program" "$action" || status=$?
        if test "$status" = 0; then
            echo "thread-exit: $program $action passed"
        else
            echo "thread-exit: $program $action failed ($status)"
            failed=1
        fi
    done
done
exit "$failed"
