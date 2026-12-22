#!/bin/sh
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
. "$root/tests/host.sh"
. "$root/tests/rows.sh"
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd -P)
native_path() { printf '%s\n' "$1"; }
shell_path() { printf '%s\n' "$1"; }
if [ "$host_os" = windows ]; then
    native_path() { cygpath -am "$1"; }
    shell_path() { cygpath -au "$1"; }
    tonic=$(native_path "$tonic")
    output=$(native_path "$output")
    here=$(native_path "$here")
    root=$(native_path "$root")
fi
systems=${TONIC_BUILD_SYSTEMS:-"cmake meson autotools make cargo cgo"}
required=${TONIC_BUILD_SYSTEMS_REQUIRED:-}
targets=${TONIC_BUILD_SYSTEMS_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"}
jobs=${TONIC_BUILD_SYSTEMS_JOBS:-2}
go=${TONIC_GO:-go}
project=$here/project
case $host_os in
linux) native=$host_arch-linux-musl ;;
windows) native=$host_arch-windows-gnu ;;
*) native=$host_arch-$host_os ;;
esac
failed=0
wanted=

missing() {
    printf '%s not run: %s\n' "$1" "$2"
    case " $required " in
    *" $system "*) failed=1 ;;
    esac
}

need() {
    for tool in "$@"; do
        command -v "$tool" > /dev/null 2>&1 || { missing "$system" "$tool is not installed"; return 1; }
    done
    for tool in "$@"; do
        option=--version
        if [ "$tool" = "$go" ]; then option=version; fi
        printf '%s uses %s: %s\n' "$system" "$tool" "$("$tool" "$option" 2>&1 | sed -n 1p)"
    done
}

write_wrapper() {
    wrapper=$1
    shift
    if [ "$host_os" = windows ]; then
        wrapper=$wrapper.cmd
        printf '@echo off\r\n"%s" %s %%*\r\n' "$tonic" "$*" > "$wrapper"
    else
        printf '#!/bin/sh\nexec "%s" %s "$@"\n' "$tonic" "$*" > "$wrapper"
        chmod +x "$wrapper"
    fi
}

target_libraries() {
    case $(target_os "$1") in
    linux) echo "lib/lib$2.so" ;;
    macos) echo "lib/lib$2.dylib" ;;
    windows) echo "bin/*$2*.dll" ;;
    esac
}

run_program() {
    run_target "$target" "$1" "./$2" > "$work/run.log" 2>&1 || return $?
    tr -d '\r' < "$work/run.log" | grep -qx 'caught 42'
}

check_install() {
    if [ "$mode" = shared ]; then
        for library in answer failure; do
            # shellcheck disable=SC2086
            set -- "$work/install"/$(target_libraries "$target" $library)
            [ -e "$1" ] || { echo "no shared lib$library in $work/install" > "$work/run.log"; return 1; }
        done
    fi
    run_program "$work/install/bin" "main$extension"
}

case_of() {
    work=$output/$system/$target/$mode
    rm -rf "$work"
    mkdir -p "$work"
    set +e
    ( set -e; "$@" )
    status=$?
    set -e
    case $status in
    0)
        result=passed
        ;;
    77) result=built ;;
    *)
        result="failed($status)"
        failed=1
        for log in "$work"/*.log; do
            [ -f "$log" ] || continue
            echo "$log" >&2
            tail -n "${TONIC_BUILD_SYSTEMS_LOG_LINES:-25}" "$log" >&2
        done
        ;;
    esac
    printf '%s %s %s %s\n' "$system" "$target" "$mode" "$result"
}

checked() {
    log=$1
    shift
    "$@" > "$work/$log.log" 2>&1 || return 1
}

build_cmake() {
    set -- -G Ninja -S "$project" -B "$work/build" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
        -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" -DCMAKE_BUILD_TYPE=Release
    if [ "$target" = "$native" ] || [ "$target" = "$host_arch-$host_os-none" ]; then set -- "$@" -DTONIC_NATIVE=ON; fi
    case $target in
    *-freestanding* | *-linux-none*) ;;
    *)
        set -- "$@" -DTONIC_LIBRARIES="$(printf %s "$mode" | tr '[:lower:]' '[:upper:]')"
        ;;
    esac
    checked configure cmake "$@" || return 1
    checked build cmake --build "$work/build" -j "$jobs" || return 1
    case $target in
    *-freestanding* | *-linux-none*) return 77 ;;
    esac
    checked install cmake --install "$work/build" --prefix "$work/install" || return 1
    check_install
}

prepare_decoys() {
    version=$("$tonic" --version | sed -n 's/.*clang version \([0-9]*\.[0-9]*\)\..*/\1/p')
    decoys=$output/decoys
    mkdir -p "$decoys"
    for name in clang-scan-deps "clang-scan-deps${version%.*}" "clang-scan-deps-${version%.*}" "clang-scan-deps-$version"; do
        printf '#!/bin/sh\necho "$0 is not the scanner of tonic" >&2\nexit 1\n' > "$decoys/$name"
        chmod +x "$decoys/$name"
    done
}

build_cmake_scanned() {
    checked configure env PATH="$(cd "$decoys" && pwd):$PATH" cmake -G Ninja -S "$here/$mode" -B "$work/build" \
        -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" -DCMAKE_BUILD_TYPE=Release || return 1
    checked build cmake --build "$work/build" -j "$jobs" || return 1
    run_program "$work/build" "main$extension"
}

build_cmake_sdk() {
    sdk=$(host_sdk "$target")
    set -- -G Ninja -S "$here/sdk" -B "$work/build" -DCMAKE_BUILD_TYPE=Release
    if [ "$mode" = sdk ]; then
        set -- "$@" "-DCMAKE_C_COMPILER=$tonic;cc;-target;$target" "-DCMAKE_CXX_COMPILER=$tonic;c++;-target;$target" \
            -DCMAKE_OSX_ARCHITECTURES="$(printf %s "${target%%-*}" | sed 's/aarch64/arm64/')"
    else
        set -- "$@" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" \
            -DCMAKE_OSX_SYSROOT="$sdk"
    fi
    checked configure cmake "$@" || return 1
    checked build cmake --build "$work/build" -j "$jobs" || return 1
    run_program "$work/build" main
}

meson_system() {
    case $1 in
    macos) echo darwin ;;
    *) echo "$1" ;;
    esac
}

build_meson() {
    arch=${target%%-*}
    cat > "$work/cross.ini" <<EOF
[binaries]
c = ['$tonic', 'cc', '-target', '$target']
cpp = ['$tonic', 'c++', '-target', '$target']
ar = ['$tonic', 'ar']
ranlib = ['$tonic', 'ranlib']

[host_machine]
system = '$(meson_system "$(target_os "$target")")'
cpu_family = '$arch'
cpu = '$arch'
endian = 'little'
EOF
    prefix=$work/install
    destination=
    if [ "$host_os" = windows ] && [ "$(target_os "$target")" != windows ]; then
        prefix=/install
        destination=$work
    fi
    checked configure env MSYS2_ARG_CONV_EXCL=/install meson setup "$work/build" "$project" --cross-file "$work/cross.ini" --prefix "$prefix" \
        --libdir lib --buildtype release --default-library "$mode" || return 1
    checked build meson compile -C "$work/build" -j "$jobs" || return 1
    checked install env DESTDIR="$destination" meson install -C "$work/build" || return 1
    check_install
}

prepare_autotools() {
    libtoolize=libtoolize
    if command -v glibtoolize > /dev/null 2>&1; then libtoolize=glibtoolize; fi
    autotools=$(shell_path "$output")/autotools/source
    rm -rf "$autotools"
    mkdir -p "$autotools/m4" "$autotools/build-aux"
    cp "$project"/*.c "$project"/*.cpp "$project"/*.h "$project/configure.ac" "$project/Makefile.am" "$autotools/"
    (cd "$autotools" && LIBTOOLIZE=$libtoolize autoreconf -fi) > "$output/autotools/autoreconf.log" 2>&1
}

build_autotools() {
    tonic=$(shell_path "$tonic")
    work=$(shell_path "$work")
    arch=${target%%-*}
    case $(target_os "$target") in
    macos) triple=$arch-apple-darwin ;;
    windows) triple=$arch-w64-mingw32 ;;
    *) triple=$arch-unknown-linux-${target##*-} ;;
    esac
    case $mode in
    static) set -- --disable-shared ;;
    shared) set -- --disable-static ;;
    esac
    case $target in
    x86_64-windows-gnu) set -- "$@" LD="$tonic ld.lld -m i386pep" ;;
    aarch64-windows-gnu) set -- "$@" LD="$tonic ld.lld -m arm64pe" ;;
    esac
    mkdir "$work/build"
    cd "$work/build"
    checked configure "$autotools/configure" --host="$triple" --prefix="$work/install" "$@" \
        CC="$tonic cc -target $target" CXX="$tonic c++ -target $target" AR="$tonic ar" RANLIB="$tonic ranlib" \
        STRIP=: OBJCOPY="$tonic objcopy" DLLTOOL="$tonic dlltool" || return 1
    checked build make -j "$jobs" || return 1
    checked install make install || return 1
    check_install
}

build_make() {
    checked build make -C "$work" -j "$jobs" -f "$project/make.mk" SOURCE="$project" SYSTEM="$(target_os "$target")" \
        CC="$tonic cc -target $target" CXX="$tonic c++ -target $target" AR="$tonic ar" RC="$tonic rc" CFLAGS=-O2 CXXFLAGS=-O2 || return 1
    status=0
    run_program "$work" "main-static$extension" || status=$?
    [ $status -eq 0 ] || return $status
    run_program "$work" "main-shared$extension"
}

rust_target() {
    arch=${1%%-*}
    case $1 in
    *-macos) echo "$arch-apple-darwin" ;;
    aarch64-windows-gnu) echo aarch64-pc-windows-gnullvm ;;
    x86_64-windows-gnu) echo x86_64-pc-windows-gnu ;;
    *) echo "$arch-unknown-linux-${1##*-}" ;;
    esac
}

cargo_builds() {
    log=$1
    flags=$2
    shift 2
    checked "$log" env RUSTFLAGS="$flags" "$variable=$wrapper" ANSWER_PROJECT="$project" TONIC="$tonic" TONIC_TARGET="$target" \
        CARGO_TARGET_DIR="$work/target" cargo build --offline --locked --release -j "$jobs" --target "$triple" \
        --manifest-path "$work/source/Cargo.toml" "$@"
}

build_cargo() {
    triple=$(rust_target "$target")
    write_wrapper "$work/cc" cc -target "$target"
    variable=CARGO_TARGET_$(printf %s "$triple" | tr 'a-z-' 'A-Z_')_LINKER
    cp -R "$here/cargo" "$work/source"
    cargo_builds build '' --bin main || return 1
    flags=
    case $target in *-musl) flags='-C target-feature=-crt-static' ;; esac
    cargo_builds library "$flags" --lib || return 1
    run_program "$work/target/$triple/release" "main$extension"
}

build_cgo() {
    case ${target%%-*} in
    x86_64) architecture=amd64 ;;
    aarch64) architecture=arm64 ;;
    esac
    case $(target_os "$target") in
    macos) system_name=darwin ;;
    *) system_name=$(target_os "$target") ;;
    esac
    options=$(sdk_options "$target")
    cp -R "$here/cgo" "$work/source"
    cd "$work/source"
    checked build env CGO_ENABLED=1 GOOS=$system_name GOARCH=$architecture GOTOOLCHAIN=local GOFLAGS=-trimpath \
        GOCACHE="$output/cgo/cache" GOPATH="$output/cgo/path" CC="$tonic cc -target $target$options" CXX="$tonic c++ -target $target$options" \
        "$go" build -p "$jobs" -buildmode="$mode" -o "$work/main$extension" . || return 1
    if [ "$mode" = c-shared ]; then return 77; fi
    run_program "$work" "main$extension"
}

build_target() {
    system=$1
    target=$2
    modes=$3
    build=$4
    failed=0
    extension=
    case $target in *windows*) extension=.exe ;; esac
    for mode in $modes; do case_of "$build"; done
    return $failed
}

each_target() {
    for target in $targets; do
        case $system-$(target_os "$target") in
        autotools-windows) ;;
        autotools-*)
            if [ "$host_os" = windows ]; then
                echo "autotools $target not run: configure is slow in MSYS2, so only Windows targets are built there"
                continue
            fi
            ;;
        cmake-macos)
            if [ "$host_os" != macos ]; then
                echo "cmake $target not run: CMake needs install_name_tool"
                continue
            fi
            ;;
        cgo-macos)
            if [ "$host_os" != macos ]; then
                echo "cgo $target not run: Go links CoreFoundation, which only the SDK of a macOS host has"
                continue
            fi
            ;;
        cargo-*)
            triple=$(rust_target "$target")
            if ! libraries=$(rustc --print target-libdir --target "$triple"); then
                missing "cargo $target" "rustc does not know $triple"
                continue
            fi
            if [ ! -d "$libraries" ]; then
                missing "cargo $target" "the $triple standard library is not installed"
                continue
            fi
            ;;
        esac
        row build_target "$system" "$target" "$1" "$2"
    done
}

for system in $required; do
    case $system in
    cmake) wanted="$wanted cmake-static cmake-shared cmake-scan cmake-modules" ;;
    meson | autotools) wanted="$wanted $system-static $system-shared" ;;
    make) wanted="$wanted make-both" ;;
    cargo) wanted="$wanted cargo-release" ;;
    cgo) wanted="$wanted cgo-exe cgo-pie" ;;
    esac
done
begin_rows "$output/rows"
for system in $systems; do
    case $system in
    cmake)
        need cmake ninja || continue
        each_target "static shared" build_cmake
        prepare_decoys
        each_target "scan modules" build_cmake_scanned
        for target in $targets; do
            if [ "$host_os-$(target_os "$target")" = macos-macos ]; then row build_target cmake "$target" "sdk toolchain-sdk" build_cmake_sdk; fi
        done
        if [ -z "${TONIC_BUILD_SYSTEMS_TARGETS:-}" ]; then
            for target in wasm32-freestanding wasm64-freestanding x86_64-linux-none aarch64-linux-none; do
                row build_target cmake "$target" static build_cmake
            done
        fi
        ;;
    meson)
        need meson ninja || continue
        each_target "static shared" build_meson
        ;;
    autotools)
        need autoreconf automake make || continue
        if ! prepare_autotools; then
            cat "$output/autotools/autoreconf.log" >&2
            echo 'autotools failed: autoreconf'
            failed=1
            continue
        fi
        each_target "static shared" build_autotools
        ;;
    make)
        need make || continue
        each_target both build_make
        ;;
    cargo)
        need cargo rustc || continue
        each_target release build_cargo
        ;;
    cgo)
        need "$go" || continue
        each_target "exe pie c-shared" build_cgo
        ;;
    *)
        echo "build-systems: unknown build system $system" >&2
        exit 2
        ;;
    esac
done
run_rows
if [ "$rows_failed" -ne 0 ]; then failed=1; fi
passed=$(cat "$rows"/*.out 2> /dev/null | awk '$4 == "passed" { printf " %s/%s-%s", $2, $1, $3 }')
if [ -n "$wanted" ] && [ -z "${TONIC_BUILD_SYSTEMS_TARGETS:-}" ]; then
    require_native "$passed" $wanted || failed=1
fi
exit $failed
