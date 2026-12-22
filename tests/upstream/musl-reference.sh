#!/usr/bin/env bash
set -euo pipefail

if [ $# -ne 5 ]; then
    echo "usage: tests/upstream/musl-reference.sh CLANG LLVM_SOURCES MUSL_SOURCES KERNEL_HEADERS WORK" >&2
    exit 2
fi
bin=$(cd "$(dirname "$1")" && pwd)
prefix=$(dirname "$bin")
llvm=$(cd "$2" && pwd)
musl=$(cd "$3" && pwd)
kernel=$(cd "$4" && pwd)
mkdir -p "$5"
work=$(cd "$5" && pwd)
arch=${MUSL_REFERENCE_ARCH:-$(uname -m)}
target=$arch-unknown-linux-musl
sysroot=$prefix/$target
resource=$("$bin/clang" -print-resource-dir)
jobs=${TONIC_JOBS:-4}

configure() {
    local source=$1 build=$2
    shift 2
    cmake -S "$source" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR="$arch" -DCMAKE_SYSROOT="$sysroot" \
        -DCMAKE_C_COMPILER="$bin/clang" -DCMAKE_CXX_COMPILER="$bin/clang++" -DCMAKE_ASM_COMPILER="$bin/clang" \
        -DCMAKE_C_COMPILER_TARGET="$target" -DCMAKE_CXX_COMPILER_TARGET="$target" -DCMAKE_ASM_COMPILER_TARGET="$target" \
        -DCMAKE_AR="$bin/llvm-ar" -DCMAKE_RANLIB="$bin/llvm-ranlib" -DCMAKE_NM="$bin/llvm-nm" \
        -DCMAKE_C_COMPILER_WORKS=ON -DCMAKE_CXX_COMPILER_WORKS=ON \
        -DLLVM_ENABLE_PER_TARGET_RUNTIME_DIR=ON -DLLVM_DEFAULT_TARGET_TRIPLE="$target" -DLLVM_USE_LINKER=lld \
        -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON -DCOMPILER_RT_INSTALL_PATH="$resource" -DCOMPILER_RT_INCLUDE_TESTS=OFF "$@"
}

mkdir -p "$work/musl"
(cd "$work/musl" && CC="$bin/clang --target=$target" AR="$bin/llvm-ar" RANLIB="$bin/llvm-ranlib" \
    LDFLAGS=-fuse-ld=lld LIBCC="$resource/lib/$target/libclang_rt.builtins.a" \
    "$musl/configure" --target="$target" --prefix=/usr --syslibdir=/lib)
make -C "$work/musl" DESTDIR="$sysroot" install-headers
cp -RL "$kernel/linux" "$kernel/asm-generic" "$sysroot/usr/include/"
if [ -d "$kernel/asm" ]; then
    cp -RL "$kernel/asm" "$sysroot/usr/include/"
else
    cp -RL "$kernel/$arch-linux-gnu/asm" "$sysroot/usr/include/"
fi

configure "$llvm/compiler-rt/lib/builtins" "$work/builtins" -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY
cmake --build "$work/builtins" -j "$jobs" --target install
make -C "$work/musl" -j "$jobs" DESTDIR="$sysroot" install

configure "$llvm/runtimes" "$work/runtimes" -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DCMAKE_C_FLAGS="-rtlib=compiler-rt -unwindlib=none" -DCMAKE_CXX_FLAGS="-rtlib=compiler-rt -unwindlib=none -nostdlib++" \
    -DLLVM_ENABLE_RUNTIMES="compiler-rt;libunwind;libcxxabi;libcxx" -DLLVM_INCLUDE_TESTS=OFF \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DLIBUNWIND_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBCXXABI_USE_LLVM_UNWINDER=ON -DLIBCXXABI_USE_COMPILER_RT=ON \
    -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=ON -DLIBCXX_HAS_MUSL_LIBC=ON -DLIBCXX_USE_COMPILER_RT=ON -DLIBCXX_INCLUDE_BENCHMARKS=OFF \
    -DCOMPILER_RT_BUILD_BUILTINS=OFF -DCOMPILER_RT_BUILD_LIBFUZZER=OFF -DCOMPILER_RT_BUILD_MEMPROF=OFF \
    -DCOMPILER_RT_BUILD_ORC=OFF -DCOMPILER_RT_BUILD_PROFILE=OFF -DCOMPILER_RT_BUILD_XRAY=OFF -DCOMPILER_RT_BUILD_CTX_PROFILE=OFF \
    -DCOMPILER_RT_BUILD_GWP_ASAN=OFF -DCOMPILER_RT_SANITIZERS_TO_BUILD="asan;tsan" \
    -DCOMPILER_RT_USE_BUILTINS_LIBRARY=ON -DCOMPILER_RT_USE_LLVM_UNWINDER=ON -DCOMPILER_RT_CXX_LIBRARY=libcxx
cmake --build "$work/runtimes" -j "$jobs" --target install
printf '%s\n' "--sysroot=<CFGDIR>/../$target" -stdlib=libc++ -rtlib=compiler-rt -unwindlib=libunwind -fuse-ld=lld > "$bin/clang-musl.cfg"
printf '#!/bin/sh\nexec "${0%%/*}/clang" --config="${0%%/*}/clang-musl.cfg" "$@"\n' > "$bin/clang-musl"
chmod +x "$bin/clang-musl"
echo "$bin/clang-musl"
