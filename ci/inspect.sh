set -eux
t=$1
if [ "$RUNNER_OS" = Windows ]; then t=$(cygpath -am "$t"); fi
for target in "$2" aarch64-macos; do
    b=build/demo-$target
    cmake -S tests/build-systems/example -G Ninja -B "$b" -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$t" -DTONIC_TARGET="$target" -DCMAKE_INSTALL_RPATH=@loader_path/../lib
    cmake --build "$b"
    grep -A3 'execute_process(COMMAND' "$b/cmake_install.cmake"
    cmake --install "$b" --strip --prefix "$PWD/$b/out"
done
cd "$b"
cp count_SHARED probe
"$t" strip -u -r probe || echo "Apple flags exit $?"
"$t" strip -r probe || echo "Apple -r exit $?"
"$t" strip -x libtally_SHARED.dylib
"$t" strip count_STATIC
"$t" install_name_tool -add_rpath @loader_path/test probe
if "$t" bitcode-strip --help; then exit 1; fi
