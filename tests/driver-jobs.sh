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
printf '#include <stdio.h>\n#pragma clang __debug crash\n' > header.c
printf '#include <vector>\n#pragma clang __debug crash\n' > header.cpp

reproduces() {
    label=$1
    source=$2
    text=$3
    shift 3
    rm -rf reports
    breaks "$label" -fcrash-diagnostics-dir=reports "$@" -c "$source" -o crash.o
    script=$(ls reports/"${source%.*}"-*.sh 2> list || :)
    if [ ! -f "$script" ]; then
        fail "$label writes no script"
        return 0
    fi
    grep -Fq "$(basename "$script")" log || fail "$label does not name the script"
    grep -Fq "$(basename "${script%.sh}.${source##*.}")" log || fail "$label does not name the source"
    grep -q "$text" "${script%.sh}.${source##*.}" || fail "$label writes a source without its headers"
    if (cd reports && sh "$(basename "$script")") > out 2> log; then fail "$label writes a script that does not crash"; fi
    grep -q 'Stack dump:' log || fail "$label writes a script that fails with $(head -n 1 log)"
}
reproduces_link() {
    label=$1
    linker=$2
    shift 2
    rm -rf reports
    breaks "$label" -gen-reproducer=error -fcrash-diagnostics=all -fcrash-diagnostics-dir=reports "$@" unlinked.c -o program.exe
    archive=$(ls reports/linker-crash-*.tar 2> list || :)
    if [ ! -f "$archive" ]; then
        fail "$label writes no archive"
        return 0
    fi
    case $(uname -s) in
        MINGW* | MSYS*) return 0 ;;
    esac
    tar -xf "$archive" -C reports
    if (cd "${archive%.tar}" && "$tonic" "$linker" @response.txt) > out 2> log; then fail "$label writes an archive that links"; fi
    grep -q 'undefined symbol: _*absent_function' log || fail "$label writes an archive that fails with $(head -n 1 log)"
    if grep -Eq 'cannot open|unable to find|library not found|could not open' log; then fail "$label leaves out a file: $(head -n 1 log)"; fi
}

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
    breaks "$target crash" -target "$target" -fcrash-diagnostics-dir=reports -c crash.c main.c
    grep -q 'Stack dump:' log || fail "$target crash prints no stack"
    grep -q 'Program arguments:.*crash\.c' log || fail "$target crash does not print its arguments"
    grep -q 'clang frontend command failed' log || fail "$target crash does not name the compiler"
    absent "$target crash" crash.o crash.o-* crash-*
    [ -f main.o ] || fail "$target crash stops the other source"

    reproduces "$target crash in C" header.c printf -target "$target"
    reproduces "$target crash in C++" header.cpp 'class vector' -target "$target"
    case $target in
        *-macos) linker=ld64.lld ;;
        *-windows-*) linker=lld-link ;;
        *) linker=ld.lld ;;
    esac
    reproduces_link "$target link that fails" "$linker" -target "$target"
done

rm -rf reports
runs success -fcrash-diagnostics-dir=reports -c main.c -o main.o
absent success reports
breaks error -fcrash-diagnostics-dir=reports -c broken.c -o broken.o
absent error reports
TONIC_GLOBAL_CACHE_DIR=$work/cache
export TONIC_GLOBAL_CACHE_DIR
mkdir -p cache
breaks default -c header.c -o crash.o
ls temporary/header-*.sh temporary/header-*.c > list 2>&1 || fail "default crash files are missing"
rm -f temporary/header-*.sh temporary/header-*.c
[ -z "$(ls -A cache)" ] || fail "crash writes into the cache"
for option in -fno-crash-diagnostics -fcrash-diagnostics=off -gen-reproducer=off; do
    rm -rf reports
    breaks "$option" "$option" -fcrash-diagnostics-dir=reports -c crash.c -o crash.o
    absent "$option" reports
done
rm -rf reports main.o
breaks '-gen-reproducer=always' -gen-reproducer=always -fcrash-diagnostics-dir=reports -c main.c -o main.o
grep -q "failing because '-gen-reproducer' is used" log || fail '-gen-reproducer=always does not say why it fails'
[ -f main.o ] || fail '-gen-reproducer=always writes no object'
ls reports/main-*.sh > list 2>&1 || fail '-gen-reproducer=always writes no script'
breaks '-gen-reproducer=unknown' -gen-reproducer=unknown -c main.c -o main.o
grep -q "Unknown value for -gen-reproducer=: 'unknown'" log || fail '-gen-reproducer=unknown is not refused'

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
