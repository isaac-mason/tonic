#!/bin/sh
set -eu

host=$1
run=$2
directory=$3
shift 3
root=$(cd "$(dirname "$0")/../.." && pwd)
. "$root/pins"
. "$root/tests/host.sh"
version=${llvm_tag#llvmorg-}
mkdir -p "$directory"
cd "$directory"
case $host in
    x86_64-linux) name=LLVM-$version-Linux-X64.tar.zst ;;
    aarch64-linux) name=LLVM-$version-Linux-ARM64.tar.zst ;;
    aarch64-windows) name=clang+llvm-$version-aarch64-pc-windows-msvc.tar.xz ;;
    x86_64-macos | aarch64-macos | x86_64-windows) name= ;;
    *) echo "unknown Clang host $host" >&2; exit 2 ;;
esac
exe=clang
case $host in *windows) exe=clang.exe ;; esac
if [ -n "$name" ]; then
    checksum=$(gh release view "$llvm_tag" -R llvm/llvm-project --json assets \
        --jq ".assets[] | select(.name==\"$name\") | .digest")
    test -n "$checksum"
    gh release download "$llvm_tag" -R llvm/llvm-project --pattern "$name"
    test "sha256:$(digest "$name")" = "$checksum"
    case $host in
        *windows)
            # build_llvm_release.bat installs the toolchain under the archive stem.
            prefix=${name%.tar.xz}
            cmake -E tar xf "$name" -- "$prefix/bin" "$prefix/lib/clang"
            clang=$PWD/$prefix/bin/clang.exe
            ;;
        *)
            prefix=${name%.tar.zst}
            for member; do
                shift
                set -- "$@" "$prefix/$member"
            done
            zstd -dc --long=30 "$name" | tar xf - "$prefix/bin/clang" "$prefix/bin/clang-${version%%.*}" "$@" \
                "$prefix/bin/llvm-ar" "$prefix/bin/llvm-dlltool" "$prefix/bin/llvm-lib" \
                "$prefix/bin/llvm-objcopy"
            test -x "$PWD/$prefix/bin/llvm-objcopy"
            clang=$PWD/$prefix/bin/clang
            ;;
    esac
    test -f "$clang"
    rm "$name"
    echo "LLVM $name ($checksum)" > baseline.txt
else
    python=$(command -v python3 || command -v python)
    "$python" -B "$root/.github/scripts/provenance.py" fetch "$run" "clang-$host" .
    tar -xf clang.tar
    test "$(cat commit)" = "$llvm_commit"
    if [ "$host" = x86_64-windows ]; then
        grep -Eiq '^LLVM_ENABLE_LTO:[^=]+=off[[:space:]]*$' CMakeCache.txt
        grep -Eq '^LLVM_PROFDATA_FILE:[^=]+=.+profile[.]profdata' CMakeCache.txt
        grep -q '^LLVM_ENABLE_RPMALLOC:BOOL=ON' CMakeCache.txt
        grep -q '^ninja .*Sema.cpp.obj ' build-clang.cmd
        recipe="build_llvm_release.bat, Sema.cpp IR PGO, no ThinLTO"
    else
        grep -Eiq '^LLVM_ENABLE_LTO:[^=]+=thin[[:space:]]*$' CMakeCache.txt
        grep -Eq '^LLVM_PROFDATA_FILE:[^=]+=.+clang[.]profdata' CMakeCache.txt
        recipe="clang/cmake/caches/Release.cmake, ThinLTO + PGO"
    fi
    clang=$PWD/$exe
    echo "Source $llvm_commit, $recipe, build $run" > baseline.txt
fi
"$clang" --version | tee version.txt
grep -Fq "clang version $version" version.txt
printf '%s\n' "$clang" > path
