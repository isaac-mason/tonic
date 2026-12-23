#!/bin/sh
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
. "$here/host.sh"
cd "$1"
target=$2
case $target in
"$host_arch"-"$host_os"*) ;;
*) echo "cannot run $target on $host_arch-$host_os"; exit 1 ;;
esac
extension=
if test "$host_os" = windows; then extension=.exe; fi
failed=0
for form in together program; do
    for test_name in derived standard number text reverse type cast rethrow current uncaught category output thread tls locale; do
        expected="$test_name ok"
        if test "$test_name" = output; then expected="library 2a $expected"; fi
        status=0
        "./$form$extension" "$test_name" > result 2>&1 || status=$?
        actual=$(tr -d '\r' < result)
        if test "$status" != 0 || test "$actual" != "$expected"; then
            echo "$target $form $test_name failed ($status) $actual"
            failed=1
        else
            echo "$target $form $actual"
        fi
    done
done
exit "$failed"
