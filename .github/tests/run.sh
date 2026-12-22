#!/usr/bin/env bash
set -uo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
failed=
for test in "$here"/*.sh "$here"/*.py; do
    name=${test##*/}
    [ "$name" != run.sh ] || continue
    echo "== $name"
    case $name in
    *.py) python3 -B "$test" ;;
    *) bash "$test" ;;
    esac || failed="$failed $name"
done
if [ -n "$failed" ]; then
    echo "CI script tests failed:$failed" >&2
    exit 1
fi
