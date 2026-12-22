#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir temporary
TMPDIR=$work/temporary
TMP=$TMPDIR
TEMP=$TMPDIR
export TMPDIR TMP TEMP

failures=0
fail() {
    echo "driver-jobs: $*" >&2
    failures=$((failures + 1))
}
runs() {
    label=$1
    shift
    "$tonic" cc "$@" > out 2> log || fail "$label: $(head -n 3 log)"
}
breaks() {
    label=$1
    shift
    if "$tonic" cc "$@" > out 2> log; then fail "$label succeeds"; fi
}
absent() {
    label=$1
    shift
    for path; do
        if [ -e "$path" ]; then fail "$label leaves $path"; fi
    done
}

echo 'int main(void) { return 0; }' > main.c
echo 'int helper(void) { return 0; }' > helper.c
echo 'int broken(void) { return missing; }' > broken.c
echo 'int absent_function(void); int main(void) { return absent_function(); }' > unlinked.c
echo '#pragma clang __debug crash' > crash.c

for target in x86_64-linux-musl x86_64-linux-gnu x86_64-windows-gnu aarch64-macos; do
    runs "$target -fdriver-only" -target "$target" -fdriver-only main.c -o program.exe
    [ ! -s log ] || fail "$target -fdriver-only prints $(head -n 1 log)"
    absent "$target -fdriver-only" program.exe
    runs "$target -fdriver-only -v" -target "$target" -fdriver-only -v main.c -o program.exe
    grep -q 'cc1.*-main-file-name' log || fail "$target -fdriver-only -v prints no compile"
    grep -Eq '"?(ld|ld64)\.lld"? ' log || fail "$target -fdriver-only -v prints no link"
    absent "$target -fdriver-only -v" program.exe

    runs "$target -v" -target "$target" -v main.c helper.c -o program.exe
    compiles=$(grep -c 'cc1.*-main-file-name' log || :)
    [ "$compiles" = 2 ] || fail "$target -v prints $compiles compiles of 2"
    [ -f program.exe ] || fail "$target -v makes no program"

    echo old > broken.o
    breaks "$target broken compile" -target "$target" -c broken.c -o broken.o
    absent "$target broken compile" broken.o
    echo old > program.exe
    breaks "$target broken link" -target "$target" unlinked.c -o program.exe
    absent "$target broken link" program.exe
    grep -q 'linker command failed with exit code 1' log || fail "$target broken link does not say so"

    rm -f main.o helper.o
    breaks "$target one source of three" -target "$target" -c main.c broken.c helper.c
    if [ ! -f main.o ] || [ ! -f helper.o ]; then fail "$target stops at the first source that fails"; fi
    absent "$target one source of three" broken.o

    rm -f crash.o* main.o
    breaks "$target crash" -target "$target" -c crash.c main.c
    grep -q 'Stack dump:' log || fail "$target crash prints no stack"
    grep -q 'Program arguments:.*crash\.c' log || fail "$target crash does not print its arguments"
    grep -q 'clang frontend command failed' log || fail "$target crash does not name the compiler"
    absent "$target crash" crash.o crash.o-* crash-*
    [ -f main.o ] || fail "$target crash stops the other source"
done

runs '-fproc-stat-report' -fproc-stat-report -c main.c -o main.o
grep -q 'output=main\.o, total=' out || fail '-fproc-stat-report prints nothing'
runs '-fno-integrated-cc1' -fno-integrated-cc1 -v main.c -o program.exe
if grep -q 'in-process' log; then fail '-fno-integrated-cc1 compiles in process'; fi

left=$(ls temporary)
[ -z "$left" ] || fail "temporary files are left: $left"

if [ "$failures" -ne 0 ]; then
    echo "driver jobs: $failures failed" >&2
    exit 1
fi
echo 'driver jobs passed'
