#!/bin/sh
set -eu

host=$1
run=$2
directory=$3
root=$(cd "$(dirname "$0")/../.." && pwd)
. "$root/pins"
. "$root/tests/host.sh"
version=${llvm_tag#llvmorg-}
mkdir -p "$directory"
cd "$directory"
case $host in
    x86_64-linux) name=LLVM-$version-Linux-X64.tar.zst ;;
    aarch64-linux) name=LLVM-$version-Linux-ARM64.tar.zst ;;
    aarch64-windows) name=clang+llvm-$version-aarch64-pc-windows-msvc.tar.zst ;;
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
    cmake -E tar tf "$name" > members
    case $host in
        *windows) files='/bin/(clang\.exe|[^/]+\.dll)$' ;;
        *) files='/bin/clang(-[0-9]+)?$|/lib[^/]*/lib[^/]+\.so(\.[^/]*)?$' ;;
    esac
    set --
    while IFS= read -r member; do
        set -- "$@" "$member"
    done <<EOF
$(tr -d '\r' < members | grep -E "$files")
EOF
    test "$#" -gt 0
    cmake -E tar xf "$name" -- "$@"
    rm "$name"
    set -- "$PWD"/*/bin/"$exe"
    test "$#" -eq 1
    clang=$1
    echo "LLVM $name ($checksum)" > baseline.txt
else
    gh run download "$run" -R "$GITHUB_REPOSITORY" --name "clang-$host"
    tar -xf clang.tar
    test "$(cat commit)" = "$llvm_commit"
    grep -Eiq '^LLVM_ENABLE_LTO:[^=]+=thin[[:space:]]*$' CMakeCache.txt
    grep -Eq '^LLVM_PROFDATA_FILE:[^=]+=.+clang.profdata' CMakeCache.txt
    clang=$PWD/$exe
    echo "Source $llvm_commit, clang/cmake/caches/Release.cmake, ThinLTO + PGO, build $run" > baseline.txt
fi
"$clang" --version | tee version.txt
grep -Fq "clang version $version" version.txt
printf '%s\n' "$clang" > path
