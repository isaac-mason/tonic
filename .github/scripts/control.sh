#!/bin/sh
# Optional compare-link split.
#   control.sh relink  <enabled> <target> <exe-suffix> [--out PATH]
#   control.sh compare <enabled> <target> <exe-suffix> \
#       --release DIR --control TAR --scratch DIR
# The target and executable suffix ("" or ".exe") are always explicit.
set -eu
export SOURCE_DATE_EPOCH=0

usage() {
    echo "usage: control.sh relink <enabled> <target> <exe-suffix> [--out PATH]" >&2
    echo "       control.sh compare <enabled> <target> <exe-suffix> --release DIR --control TAR --scratch DIR" >&2
    exit 2
}

root=$(cd "$(dirname "$0")/../.." && pwd)

mode=${1:-}
case $mode in
    relink | compare) ;;
    *) usage ;;
esac
shift

enabled=${1:-false}
if [ $# -gt 0 ]; then shift; fi
case $enabled in
    true | 1 | yes | on) ;;
    false | 0 | no | off | "") exit 0 ;;
    *)
        echo "control: invalid enabled value: $enabled" >&2
        exit 2
        ;;
esac

[ $# -ge 2 ] || usage
target=$1
suffix=$2
shift 2
executable=tonic$suffix

case $target in
    aarch64-macos | x86_64-macos)
        strip=-Wl,-dead_strip,-S,-x
        object=o
        expected_suffix=
        ;;
    aarch64-linux-musl | x86_64-linux-musl | aarch64-linux-gnu | x86_64-linux-gnu)
        strip=-Wl,--gc-sections,--strip-all
        object=o
        expected_suffix=
        ;;
    aarch64-windows-gnu | x86_64-windows-gnu)
        strip=-Wl,--gc-sections,--strip-all
        object=obj
        expected_suffix=.exe
        ;;
    *)
        echo "control: unsupported target: $target" >&2
        exit 1
        ;;
esac
if [ "$suffix" != "$expected_suffix" ]; then
    echo "control: target $target requires executable suffix '$expected_suffix', got '$suffix'" >&2
    exit 1
fi

if [ "$mode" = relink ]; then
    out=$root/control-$target.tar
    while [ $# -gt 0 ]; do
        case $1 in
            --out)
                [ $# -ge 2 ] || usage
                out=$2
                shift 2
                ;;
            *) usage ;;
        esac
    done

    work=${TONIC_BUILD:-$root/build}/cross/$target
    case $(uname -s) in
        MINGW* | MSYS* | CYGWIN*)
            if command -v cygpath > /dev/null 2>&1; then
                work=$(cygpath -au "$work")
            fi
            ;;
    esac
    build=$work/tonic-build
    release=$work/out/$executable
    [ -f "$release" ] || { echo "control: missing release executable $release" >&2; exit 1; }
    [ -f "$build/$executable" ] || { echo "control: missing built executable $build/$executable" >&2; exit 1; }
    cmp "$release" "$build/$executable"
    cache=$build/CMakeCache.txt
    [ -f "$cache" ] || { echo "control: missing $cache" >&2; exit 1; }
    flags=$(sed -n 's/^CMAKE_EXE_LINKER_FLAGS:STRING=//p' "$cache")
    case $flags in
        "$strip") control= ;;
        "$strip",--thinlto-jobs=*) control=-Wl,${flags#"$strip",} ;;
        *)
            echo "control: unexpected release linker flags: $flags" >&2
            exit 1
            ;;
    esac

    scratch=$(mktemp -d "$work/control.XXXXXXXX")
    trap 'rm -rf "$scratch"' EXIT
    objects() {
        (cd "$build/CMakeFiles/tonic.dir/src" && cmake -E sha256sum *.cpp."$object")
    }
    objects > "$scratch/release.objects"
    [ -s "$scratch/release.objects" ] || { echo "control: no object hashes" >&2; exit 1; }
    cmake -S "$root" -B "$build" "-DCMAKE_EXE_LINKER_FLAGS=$control"
    cmake --build "$build" --target tonic
    flags=$(sed -n 's/^CMAKE_EXE_LINKER_FLAGS:STRING=//p' "$cache")
    if [ "$flags" != "$control" ]; then
        echo "control: linker flags changed to '$flags', expected '$control'" >&2
        exit 1
    fi
    objects > "$scratch/control.objects"
    if ! cmp "$scratch/release.objects" "$scratch/control.objects"; then
        echo "control: object hashes changed during control relink" >&2
        exit 1
    fi
    [ -f "$build/$executable" ] || { echo "control: missing control executable $build/$executable" >&2; exit 1; }
    mkdir -p "$(dirname "$out")"
    tar -cf "$out" -C "$build" "$executable"
    echo "control: wrote $out"
    exit 0
fi

host_system=$(uname -s)
host_machine=$(uname -m)
case $host_system in
    Darwin) host_os=macos ;;
    Linux) host_os=linux ;;
    MINGW* | MSYS* | CYGWIN*)
        host_os=windows
        host_machine=${RUNNER_ARCH:-${PROCESSOR_ARCHITEW6432:-${PROCESSOR_ARCHITECTURE:-$host_machine}}}
        ;;
    *)
        echo "control: unsupported host: $host_system" >&2
        exit 1
        ;;
esac
case $host_machine in
    arm64 | aarch64 | ARM64) host_arch=aarch64 ;;
    x86_64 | AMD64 | amd64 | X64) host_arch=x86_64 ;;
    *) host_arch=$host_machine ;;
esac
case $host_os in
    macos) host_target=$host_arch-macos ;;
    linux) host_target=$host_arch-linux-musl ;;
    windows) host_target=$host_arch-windows-gnu ;;
esac
if [ "$target" != "$host_target" ]; then
    echo "control: target $target does not match native host $host_target" >&2
    exit 1
fi

release_dir=
control_tar=
scratch=
while [ $# -gt 0 ]; do
    case $1 in
        --release)
            [ $# -ge 2 ] || usage
            release_dir=$2
            shift 2
            ;;
        --control)
            [ $# -ge 2 ] || usage
            control_tar=$2
            shift 2
            ;;
        --scratch)
            [ $# -ge 2 ] || usage
            scratch=$2
            shift 2
            ;;
        *) usage ;;
    esac
done
[ -n "$release_dir" ] && [ -n "$control_tar" ] && [ -n "$scratch" ] || usage
[ -d "$release_dir" ] || { echo "control: missing release directory $release_dir" >&2; exit 1; }
[ -f "$release_dir/$executable" ] || { echo "control: missing release executable $release_dir/$executable" >&2; exit 1; }
[ -d "$release_dir/lib" ] || { echo "control: missing release library directory $release_dir/lib" >&2; exit 1; }
[ -f "$control_tar" ] || { echo "control: missing control archive $control_tar" >&2; exit 1; }

mkdir -p "$scratch"
scratch=$(cd "$scratch" && pwd)
release_dir=$(cd "$release_dir" && pwd)
rm -rf "$scratch/programs" "$scratch/ubsan" "$scratch/lib" "$scratch/control"
cp -R "$release_dir/lib" "$scratch/lib"
mkdir -p "$scratch/control"
members=$(tar -tf "$control_tar")
if [ "$members" != "$executable" ]; then
    echo "control: unexpected control archive members" >&2
    exit 1
fi
tar -xf "$control_tar" -C "$scratch/control"
control=$scratch/control/$executable
[ -f "$control" ] || { echo "control: missing control executable in archive" >&2; exit 1; }

compare() {
    exe=$1
    label=$2
    rm -rf "$scratch/programs" "$scratch/ubsan" "$scratch/$executable"
    cp "$exe" "$scratch/$executable"
    "$root/tests/programs.sh" "$scratch/$executable" "$scratch/programs" > "$scratch/$label.programs"
    "$root/tests/ubsan.sh" "$scratch/$executable" "$scratch/ubsan" > "$scratch/$label.ubsan"
    wc -c < "$scratch/$executable" | awk -v label="$label" '{print label, $1, "bytes"}'
}
compare "$control" control
compare "$release_dir/$executable" release
for suite in programs ubsan; do
    if ! diff -u "$scratch/control.$suite" "$scratch/release.$suite"; then
        echo "control: $suite digests differ" >&2
        exit 1
    fi
    awk -v suite="$suite" '
        { n += NF - (suite == "programs" ? 2 : 3) }
        END {
            if (n != (suite == "programs" ? 60 : 18)) exit 1
            print suite, n, "identical digests"
        }' "$scratch/release.$suite"
done
