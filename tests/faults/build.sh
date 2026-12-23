#!/bin/sh
set -eu

if [ $# -lt 3 ]; then
    echo "usage: tests/faults/build.sh TARGET COPIES FAULT..." >&2
    exit 2
fi
root=$(cd "$(dirname "$0")/../.." && pwd)
target=$1
mkdir -p "$2"
copies=$(cd "$2" && pwd)
shift 2
stage1=$root/build/stage1
cross=$root/build/cross/$target
tree=$cross/tonic-build
if [ ! -f "$tree/CMakeCache.txt" ]; then
    echo "faults: $tree is missing; run TONIC_KEEP_BUILD=1 ./cross $target first" >&2
    exit 1
fi
extension=
case $target in
*-windows-*) extension=.exe ;;
*-macos)
    flags=$(sed -n 's/^CMAKE_EXE_LINKER_FLAGS:[A-Z]*=//p' "$tree/CMakeCache.txt")
    cmake -S "$root" -B "$tree" "-DCMAKE_EXE_LINKER_FLAGS=$flags -Wl,-cache_path_lto,$cross/thinlto-cache"
    ;;
esac

build() {
    cmake --build "$tree" --target tonic piece-runner-exe cache-test-exe ${TONIC_JOBS:+-j "$TONIC_JOBS"}
}

keep() {
    mkdir -p "$copies/$1/out"
    cp "$tree/tonic$extension" "$copies/$1/out/"
    cp -R "$tree/test-bin" "$copies/$1/test-bin"
    for tool in $(cat "$tree/tool-names.txt"); do
        if [ -n "$extension" ]; then cp "$tree/$tool.exe" "$copies/$1/out/"; else ln -s tonic "$copies/$1/out/$tool"; fi
    done
}

carry() {
    FAULT_HOST=$target sh "$root/tests/faults/carry.sh" "$root" "$1"
}

cd "$root"
carried=
for fault in "$@"; do
    way=$(carry "tests/faults/$fault.patch") || way=unknown
    carried="$carried $fault:${way##* }"
done
rm -rf "$copies"
build
keep clean
cp -R "$stage1/out/lib" "$copies/clean/out/lib"
for entry in $carried; do
    fault=${entry%:*}
    patch=tests/faults/$fault.patch
    case $entry in *:unknown) continue ;; esac
    if ! git apply --check "$patch"; then continue; fi
    mkdir "$copies/$fault"
    git apply "$patch"
    if [ "${entry#*:}" = stage ]; then
        mkdir "$copies/$fault/out"
        cp -R "$stage1/out/lib" "$copies/$fault/out/lib"
        sh tools/stage-install.sh "$root" "$copies/$fault/out" "$root/llvm-project" "$stage1/llvm"
    fi
    if build > "$copies/$fault/log" 2>&1; then
        keep "$fault"
    else
        echo "faults: the source does not build with $fault" >&2
        cat "$copies/$fault/log" >&2
    fi
    git apply -R "$patch"
done
