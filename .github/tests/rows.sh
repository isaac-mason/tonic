#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
. "$root/tests/rows.sh"

fail() {
    echo "FAIL: $*" >&2
    exit 1
}
prints() {
    sleep "$2"
    echo "$1 starts"
    echo "$1 warns" >&2
    echo "$1 ends"
}
leaves() {
    echo before
    false
    echo after
}
words() { printf '<%s>\n' "$@"; }
meets() {
    : > "$work/met-$1"
    tries=0
    while [ ! -f "$work/met-$2" ]; do
        tries=$((tries + 1))
        [ "$tries" -lt 100 ] || return 1
        sleep 0.1
    done
}

for jobs in 1 3; do
    export TONIC_TEST_JOBS=$jobs
    begin_rows "$work/rows"
    row prints first 0.3
    row prints second 0
    row words 'two words' '' '*' '$HOME "x"'
    row prints third 0.1
    run_rows > "$work/out" 2> "$work/err"
    [ "$rows_failed $row_count" = "0 4" ] || fail "$rows_failed of $row_count rows failed with $jobs at once"
    printf '%s\n' 'first starts' 'first ends' 'second starts' 'second ends' '<two words>' '<>' '<*>' '<$HOME "x">' 'third starts' 'third ends' > "$work/expected"
    cmp "$work/expected" "$work/out" || fail "output is mixed or out of order with $jobs at once"
    printf '%s\n' 'first warns' 'second warns' 'third warns' | cmp - "$work/err" || fail "errors are mixed or out of order with $jobs at once"

    begin_rows "$work/rows"
    row prints first 0
    row leaves
    row sh -c 'exit 7'
    row prints last 0
    run_rows > "$work/out" 2> "$work/err"
    [ "$rows_failed" -eq 2 ] || fail "$rows_failed rows failed, not 2, with $jobs at once"
    ! grep -q after "$work/out" || fail "a row went on after a failed command"
    grep -q 'last ends' "$work/out" || fail "a failed row stopped the rows after it"
done
echo "ok: rows print in order, fail alone and keep their words"

export TONIC_TEST_JOBS=2
begin_rows "$work/rows"
row meets one two
row meets two one
run_rows
[ "$rows_failed" -eq 0 ] || fail "rows do not run at the same time"
echo "ok: rows run at the same time"

begin_rows "$work/rows"
export TONIC_TEST_JOBS=1
row prints first 0
row sh -c 'rm -rf "$0/1.status"' "$work/rows"
run_rows > /dev/null 2> "$work/err"
[ "$rows_failed" -eq 1 ] || fail "a row without a status passed"
grep -q 'did not finish: prints first' "$work/err" || fail "a row without a status is not named"
echo "ok: a row that did not finish fails"
