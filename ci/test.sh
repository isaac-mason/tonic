set -eu
T=$PWD/$1
case "$RUNNER_OS" in
    Windows) ext=.exe; host=$ARCH-windows-gnu ;;
    Linux) ext=; host=$ARCH-linux-gnu ;;
    macOS) ext=; host=$(uname -m)-macos ;;
esac
python=$(command -v python3 || command -v python)
bad=0
check() {
    echo "== $*"
    "$@" || { echo "FAILED $*"; bad=1; }
}
cmake --version
wc -c "$(dirname "$T")/before$ext" "$T"
check bash ci/compare.sh "$T" "$(dirname "$T")/before$ext" "$host"
check tests/tools.sh "$T" build/tools
check tests/cmake-checks.sh "$T"
check "$python" -B tests/cmake-macos.py "$T"
check bash ci/inspect.sh "$T" "$host"
if [ "$RUNNER_OS" = macOS ]; then check bash ci/signatures.sh "$T"; fi
if [ "$RUNNER_OS" != macOS ]; then
    check env TONIC_BUILD_SYSTEMS=cmake TONIC_BUILD_SYSTEMS_TARGETS=aarch64-macos tests/build-systems/run.sh "$T" "$PWD/build/cmake-systems"
fi
if [ "$RUNNER_OS" = Linux ]; then
    check env TONIC_BUILD_SYSTEMS="meson autotools" TONIC_BUILD_SYSTEMS_TARGETS="$host" TONIC_BUILD_SYSTEMS_REQUIRED="meson autotools" tests/build-systems/run.sh "$T" "$PWD/build/systems"
    grep -h '^strip =' build/systems/meson/*/*/cross.ini || bad=1
    grep -h '^STRIP =' build/systems/autotools/*/*/build/Makefile || bad=1
fi
exit "$bad"
