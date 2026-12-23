#!/bin/sh
set -eu

copies=
if [ "${1:-}" = --built ] && [ $# -ge 3 ]; then
    copies=$(cd "$2" && pwd)
    shift 2
elif [ $# -lt 4 ] || [ "$1" = --built ]; then
    echo "usage: tests/faults/run.sh TONIC_DIRECTORY LLVM_PREFIX LLVM_SOURCES WORK [FAULT...]" >&2
    echo "       tests/faults/run.sh --built COPIES WORK [FAULT...]" >&2
    exit 2
fi
root=$(cd "$(dirname "$0")/../.." && pwd)
. "$root/tests/host.sh"
if [ -z "$copies" ]; then
    installed=$(cd "$1" && pwd)
    llvm=$(cd "$2" && pwd)
    sources=$(cd "$3" && pwd)
    shift 3
fi
mkdir -p "$1"
work=$(cd "$1" && pwd)
shift
faults=" $* "
table=$root/tests/faults/table.txt
python=$(command -v python3 || command -v python)
extension=
native=$host_arch-$host_os
case $host_os in
linux) native=$native-musl ;;
windows) native=$native-gnu extension=.exe ;;
esac

export GIT_CEILING_DIRECTORIES="$work"
export TONIC_DOCKER=0
export TONIC_GLOBAL_CACHE_DIR="$work/cache"
rm -rf "$work/source" "$work/build" "$work/out" "$work/clean" "$work/logs" "$work/cache"
mkdir -p "$work/source" "$work/clean" "$work/logs"
(cd "$root" && git ls-files -z | tar --null -T - -cf -) | tar -xf - -C "$work/source"
tonic=$work/out/tonic$extension
if [ -z "$copies" ]; then
    ln -s "$sources" "$work/source/llvm-project"
    cp -R "$installed" "$work/out"
    stage1=$(dirname "$llvm")
fi
cd "$work/source"

if [ -n "$copies" ]; then
    :
elif [ -f "$stage1/tonic-build/CMakeCache.txt" ]; then
    grep -E '^(ZLIB_(INCLUDE_DIR|LIBRARY)|zstd_(INCLUDE_DIR|LIBRARY|STATIC_LIBRARY)):' "$stage1/tonic-build/CMakeCache.txt" |
        sed 's/^\([^=]*\)=\(.*\)$/set(\1 "\2" CACHE STRING "")/; s/:[A-Z]* / /' > "$work/libraries.cmake"
else
    : > "$work/libraries.cmake"
fi

place() {
    rm -rf "$work/out" "$work/build"
    mkdir "$work/build"
    cp -R "$copies/clean/out" "$work/out"
    if [ -d "$copies/$1/out/lib" ]; then rm -rf "$work/out/lib"; fi
    (cd "$copies/$1/out" && tar -cf - .) | tar -xf - -C "$work/out"
    cp -R "$copies/$1/test-bin" "$work/build/test-bin"
}

build() {
    if [ -n "$copies" ]; then
        if [ ! -d "$copies/$1/test-bin" ]; then
            cat "$copies/$1/log"
            return 1
        fi
        place "$1"
        return
    fi
    cmake -C "$work/libraries.cmake" -S "$work/source" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="$llvm" -DTONIC_PINNED_LLVM=ON -DCMAKE_INSTALL_PREFIX="$work/out" &&
        cmake --build "$work/build" --target tonic piece-runner-exe cache-test-exe ${TONIC_JOBS:+-j "$TONIC_JOBS"} &&
        find "$work/out" -mindepth 1 -maxdepth 1 ! -name lib ! -name LICENSE ! -name NOTICES -exec rm -f {} + &&
        cmake --install "$work/build"
}

trim() {
    printf '%s\n' "$1" | sed 's/^ *//; s/ *$//'
}

run_test() {
    status=0
    (eval "$1") > "$2" 2>&1 || status=$?
    rm -rf "$TONIC_GLOBAL_CACHE_DIR"
    return $status
}

stage() {
    [ -n "$copies" ] || [ "$way" = build ] || sh "$work/source/tools/stage-install.sh" "$work/source" "$work/out" "$sources" "$llvm"
}

check() {
    log=$work/logs/$fault
    way=$(FAULT_HOST=$host sh "$root/tests/faults/carry.sh" "$work/source" "$patch" 2>&1) || { reason=$way; return 1; }
    way=${way##* }
    clean=$work/clean/$(printf '%s' "$command" | cksum | cut -d' ' -f1)
    if [ ! -f "$clean" ]; then
        build clean > "$log.build" 2>&1 || { reason="the clean source does not build"; return 1; }
        run_test "$command" "$clean.log" || { reason="the test fails without the fault, see $clean.log"; return 1; }
        mv "$clean.log" "$clean"
    fi
    git apply --check "$patch" > "$log.patch" 2>&1 || { reason="$patch no longer applies"; return 1; }
    git apply "$patch"
    result=0
    if ! stage > "$log.stage" 2>&1; then
        reason="the installed copy cannot be staged with the fault, see $log.stage"
        result=1
    elif ! build "$fault" > "$log.build" 2>&1; then
        reason="the source does not build with the fault, see $log.build"
        result=1
    elif run_test "$command" "$log.log"; then
        reason="the test passes with the fault"
        result=1
    elif ! grep -Fq -- "$line" "$log.log"; then
        reason="the test fails without '$line', see $log.log"
        result=1
    fi
    git apply -R "$patch"
    if ! stage > "$log.stage" 2>&1; then
        echo "faults: the installed copy cannot be staged without $fault, see $log.stage" >&2
        exit 1
    fi
    return $result
}

for fault in $faults; do
    if ! grep -q "^$fault |" "$table"; then
        echo "faults: $table has no row for $fault" >&2
        exit 2
    fi
done

failed=0
ran=0
exec 3< "$table"
while IFS='|' read -r fault host command line <&3; do
    case $fault in '#'* | '') continue ;; esac
    fault=$(trim "$fault")
    host=$(trim "$host")
    command=$(trim "$command")
    line=$(trim "$line" | sed "s/\$native/$native/g")
    patch=$work/source/tests/faults/$fault.patch
    if [ "$faults" != "  " ]; then
        case $faults in *" $fault "*) ;; *) continue ;; esac
    fi
    if [ "$host" != any ] && [ "$host" != "$host_os" ] && [ "$host" != "$host_arch-$host_os" ]; then
        echo "$fault skipped: needs $host"
        continue
    fi
    ran=$((ran + 1))
    if check < /dev/null; then
        echo "$fault caught: $line"
    else
        echo "$fault failed: $reason"
        failed=$((failed + 1))
    fi
done
echo "faults: $ran checked, $failed failed"
[ "$ran" -gt 0 ] && [ "$failed" -eq 0 ]
