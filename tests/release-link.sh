#!/bin/sh
# Compare a native release with the same objects linked without stripping or
# dead section removal. Run after TONIC_KEEP_BUILD=1 ./cross <target>.
set -eu
export SOURCE_DATE_EPOCH=0
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
. tests/host.sh

target=$host_arch-$host_os
exe=tonic
object=o
case $host_os in
    linux) target=$target-musl ;;
    windows) target=$target-gnu; exe=tonic.exe; object=obj ;;
esac
work=${TONIC_BUILD:-$root/build}/cross/$target
if [ "$host_os" = windows ]; then work=$(cygpath -au "$work"); fi
build=$work/tonic-build
release=$work/out/$exe
cmp "$release" "$build/$exe"
cache=$build/CMakeCache.txt
flags=$(sed -n 's/^CMAKE_EXE_LINKER_FLAGS:STRING=//p' "$cache")
case $host_os in
    macos) strip=-Wl,-dead_strip,-S,-x ;;
    *) strip=-Wl,--gc-sections,--strip-all ;;
esac
case $flags in
    "$strip") control= ;;
    "$strip",--thinlto-jobs=*) control=-Wl,${flags#"$strip",} ;;
    *) echo "unexpected release linker flags: $flags" >&2; exit 1 ;;
esac

scratch=$(mktemp -d "$work/link.XXXXXXXX")
trap 'rm -rf "$scratch"' EXIT
objects() {
    (cd "$build/CMakeFiles/tonic.dir/src" && cmake -E sha256sum *.cpp."$object")
}
objects > "$scratch/release.objects"
cmake -S "$root" -B "$build" "-DCMAKE_EXE_LINKER_FLAGS=$control"
cmake --build "$build" --target tonic
objects > "$scratch/control.objects"
cmp "$scratch/release.objects" "$scratch/control.objects"

# Use one installation directory for both compilers, including debug builds.
cp -R "$work/out/lib" "$scratch/"
compare() {
    rm -rf "$scratch/programs" "$scratch/ubsan"
    cp "$1" "$scratch/$exe"
    tests/programs.sh "$scratch/$exe" "$scratch/programs" > "$scratch/$2.programs"
    tests/ubsan.sh "$scratch/$exe" "$scratch/ubsan" > "$scratch/$2.ubsan"
    wc -c < "$scratch/$exe" | awk -v label="$2" '{print label, $1, "bytes"}'
}
compare "$build/$exe" control
compare "$release" release
for suite in programs ubsan; do
    diff -u "$scratch/control.$suite" "$scratch/release.$suite"
    awk -v suite="$suite" '
        { n += NF - (suite == "programs" ? 2 : 3) }
        END {
            if (n != (suite == "programs" ? 60 : 18)) exit 1
            print suite, n, "identical digests"
        }' "$scratch/release.$suite"
done
