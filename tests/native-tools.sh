#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
. ./pins
. ./tools/llvm_source.sh
. ./tests/host.sh
build=${TONIC_BUILD:-$root/build/native-tools}
export TONIC_BUILD=$build
host=$host_arch-$host_os
tools=$build/stage1/llvm

case ${1:-} in
    --source-only)
        llvm_checkout "$root/llvm-project" "$llvm_tag" "$llvm_commit" "$root/patches"
        ;;
    --tools | --profile-tools)
        llvm_checkout "$root/llvm-project" "$llvm_tag" "$llvm_commit" "$root/patches"
        mode=$1
        set -- -DLLVM_ENABLE_ZLIB=OFF
        if [ "$mode" = --profile-tools ]; then
            # The stage compiler compresses names in LLVM's raw profiles.
            . ./tools/fetch.sh
            fetch_archive "zlib-$zlib_version.tar.gz" "$zlib_sha256" "$(archive_url zlib "$zlib_version")"
            zlib=$build/native-zlib
            mkdir -p "$zlib"
            (cd "$zlib" && cmake -E tar xf "$archive")
            cmake -S "$zlib/zlib-$zlib_version" -B "$zlib/build" -G Ninja \
                -DCMAKE_BUILD_TYPE=Release -DZLIB_BUILD_EXAMPLES=OFF
            cmake --build "$zlib/build" --target zlibstatic
            cp "$zlib/zlib-$zlib_version/zlib.h" "$zlib/build/"
            library=libz.a
            if [ "$host_os" = windows ]; then library=zlibstatic.lib; fi
            set -- -DLLVM_ENABLE_ZLIB=FORCE_ON "-DZLIB_LIBRARY=$zlib/build/$library" "-DZLIB_INCLUDE_DIR=$zlib/build"
        fi
        if [ "$host" = aarch64-windows ]; then
            # llvm/utils/release/build_llvm_release.bat:193-208. Use this
            # toolchain only for the native tools needed to run the build.
            if [ -n "${TONIC_NATIVE_BIN:-}" ]; then export PATH="$TONIC_NATIVE_BIN:$PATH"; fi
            set -- "$@" -DCMAKE_C_COMPILER=clang-cl.exe -DCMAKE_CXX_COMPILER=clang-cl.exe \
                -DCMAKE_LINKER=lld-link.exe -DLLVM_ENABLE_LLD=ON \
                -DCMAKE_C_FLAGS=-fuse-ld=lld -DCMAKE_CXX_FLAGS=-fuse-ld=lld
        fi
        cmake -S "$root/llvm-project/llvm" -B "$tools" -G Ninja \
            -DCMAKE_BUILD_TYPE=Release -DLLVM_ENABLE_PROJECTS=clang -DCLANG_ENABLE_CIR=OFF \
            -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_ZSTD=OFF \
            -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
            -DLLVM_INCLUDE_DOCS=OFF -DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF "$@"
        set -- llvm-tblgen clang-tblgen llvm-ar llvm-ranlib llvm-rc
        if [ "$mode" = --profile-tools ]; then set -- "$@" llvm-profdata; fi
        if [ "$host_os" = macos ]; then set -- "$@" llvm-libtool-darwin; fi
        cmake --build "$tools" --target "$@"
        ;;
    *)
        echo "usage: tests/native-tools.sh --source-only | --tools | --profile-tools" >&2
        exit 2
        ;;
esac
