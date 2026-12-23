set -euxo pipefail
if [ "$RUNNER_OS" = Linux ]; then
    sudo apt-get update
    sudo apt-get install -y musl ninja-build zstd meson libtool autoconf automake
    native=$ARCH-linux
    foreign=$ARCH-windows
    ext=.exe
else
    command -v ninja || brew install ninja
    native=aarch64-macos
    foreign=x86_64-macos
    ext=
fi
export TONIC_JOBS=$(nproc 2>/dev/null || sysctl -n hw.ncpu)
export GITHUB_REF_NAME=next
.github/scripts/prebuilt.sh "llvm-$native" build/stage1/llvm
./bootstrap
.github/scripts/prebuilt.sh "llvm-cross-$foreign" "build/cross/$TARGET/prefix"
./cross "$TARGET"
git show HEAD^:src/main.cpp > src/main.cpp
for d in build/stage1 "build/cross/$TARGET"; do
    suffix=
    if [ "$d" != build/stage1 ]; then suffix=$ext; fi
    cmake --build "$d/tonic-build" --target tonic -j "$TONIC_JOBS"
    cp "$d/tonic-build/tonic$suffix" "$d/out/before$suffix"
    wc -c "$d/out/before$suffix" "$d/out/tonic$suffix"
done
git show HEAD:src/main.cpp > src/main.cpp
tests/faults/build.sh "$TARGET" copies strip install-name-tool
cp "build/cross/$TARGET/out/before$ext" copies/clean/out/
tar -cf tools.tar copies
