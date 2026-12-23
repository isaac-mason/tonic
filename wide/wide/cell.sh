#!/usr/bin/env bash
# usage: cell.sh build|test PROJECT TARGET COMPILER; exit 0 done, 78 not supported by the project (the reason is the last line)
set -eo pipefail
. "$(dirname "$0")/common.sh"
. "$wide/tools.sh"
phase=$1 project=$2 target=$3 compiler=$4
arch=${target%%-*}
os=$(os_of "$target")
gnu=$("$wide/names.sh" gnu "$target")
if [ "$compiler" != tonic ] && [ "$os" = macos ] && [ "$host_os" != macos ]; then
    echo "clang has no macOS SDK on this host; the cell of a macOS host is the reference"
    exit 78
fi
# SDL calls Apple's frameworks, which only the SDK describes.
if [ "$project" = sdl ]; then WIDE_SDK=1; fi
target_env "$target" "$compiler"
cell=$W/cells/$project-$target-$compiler
mkdir -p "$cell"
cd "$cell"
native=
[ "$os" = "$host_os" ] && [ "$arch" = "$host_arch" ] && native=1
prefix=$cell/prefix
export PATH="$W/bin:$PATH"
if [ "$phase" = test ] && [ -n "$RUN_LIBRARIES" ]; then
    if [ "$host_os" = windows ]; then export PATH="$(cygpath -u "$RUN_LIBRARIES"):$PATH"; else export LD_LIBRARY_PATH=$RUN_LIBRARIES; fi
fi
if [ "$host_os" = macos ]; then export MACOSX_DEPLOYMENT_TARGET=15.0; fi

if [ "$compiler" = tonic ] && [ "$phase" = build ]; then
    # README.md: anything that calls pkg-config outside CMake needs the target's folder.
    PKG_CONFIG_LIBDIR=$TONIC_ROOT/lib/libc/pkgconfig
else
    PKG_CONFIG_LIBDIR=$W/no-packages
fi
export PKG_CONFIG_LIBDIR

unsupported() { echo "$1"; exit 78; }
say() { echo "+ $*"; }
run() { echo "+ $*"; "$@"; }

# CMake projects
configure_cmake() {
    local source=$1 build=$2
    shift 2
    # shellcheck disable=SC2086
    run cmake -S "$source" -B "$build" -G Ninja $TOOLCHAIN -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" "$@"
}
build_cmake() { run cmake --build "$1" -j "$jobs" "${@:2}"; }
run_ctest() { (cd "$1" && run ctest --output-on-failure -j "$jobs" --timeout 300 "${@:2}"); }

# Autotools projects
configure_autotools() {
    local build=$gnu
    case $host_os in
    linux) build=$host_arch-pc-linux-gnu ;;
    macos) build=$host_arch-apple-darwin24 ;;
    windows) build=$host_arch-w64-mingw32 ;;
    esac
    say CC="$CC"
    run "$@" --build="$build" --host="$gnu" --prefix="$prefix" CC="$CC" CXX="$CXX" AR="$AR" RANLIB="$RANLIB" NM="$NM" \
        STRIP="$STRIP" OBJCOPY="$OBJCOPY" ${DLLTOOL:+DLLTOOL="$DLLTOOL"} ${WINDRES:+RC="$WINDRES"} ${LD_FOR_LIBTOOL:+LD="$LD_FOR_LIBTOOL"}
}

case $project in *-shared) shared=ON ;; *) shared=OFF ;; esac

build_openssl() {
    unpack openssl src
    cd src
    local name options=
    case $target in
    x86_64-linux*) name=linux-x86_64 ;;
    aarch64-linux*) name=linux-aarch64 ;;
    x86_64-macos) name=darwin64-x86_64 ;;
    aarch64-macos) name=darwin64-arm64 ;;
    x86_64-windows*) name=mingw64 ;;
    aarch64-windows*) name=mingwarm64 ;;
    esac
    say "./Configure $name CC=$CC"
    CC=$CC CXX=$CXX AR=$AR RANLIB=$RANLIB RC=$WINDRES ./Configure "$name" $options --prefix="$prefix"
    run make -j "$jobs"
}
test_openssl() { cd src; run make test HARNESS_JOBS="$jobs"; }

build_libpng() {
    unpack zlib zlib
    unpack libpng libpng
    configure_cmake zlib build-zlib
    build_cmake build-zlib
    run cmake --install build-zlib
    configure_cmake libpng build -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_FIND_ROOT_PATH="$prefix"
    build_cmake build
}
test_libpng() {
    if [ "$host_os" = windows ]; then export PATH="$(cygpath -u "$prefix")/bin:$PATH"; fi
    run_ctest build-zlib
    run_ctest build
}

boost_libraries="context thread filesystem serialization program_options exception"
boost_b2() {
    local target_os architecture abi format
    case $os in linux) target_os=linux format=elf abi=sysv ;; macos) target_os=darwin format=mach-o abi=sysv ;; windows) target_os=windows format=pe abi=ms ;; esac
    case $arch in x86_64) architecture=x86 ;; aarch64) architecture=arm abi=aapcs ;; esac
    run ./b2 --user-config="$cell/user-config.jam" --build-dir="$cell/build" toolset=clang-wide target-os="$target_os" \
        architecture="$architecture" address-model=64 binary-format="$format" abi="$abi" variant=release threading=multi \
        link="$([ "$shared" = ON ] && echo shared || echo static)" -j "$jobs" "$@"
}
build_boost() {
    unpack boost src
    cd src
    if [ "$host_os" = windows ]; then
        cmd //c bootstrap.bat
    else
        CC= CXX= ./bootstrap.sh
    fi
    cat > "$cell/user-config.jam" <<EOF
using clang : wide : $CXX : <archiver>"$tools/ar" <ranlib>"$tools/ranlib" ${WINDRES:+<rc>"$WINDRES"} <triple>none ;
EOF
    cat "$cell/user-config.jam"
    # shellcheck disable=SC2046
    boost_b2 --stagedir="$cell/stage" $(printf -- '--with-%s ' $boost_libraries) stage
}
test_boost() {
    cd src
    local failed=0 library
    for library in $boost_libraries; do
        [ -d "libs/$library/test" ] || { echo "boost: no tests of $library in this archive"; failed=1; continue; }
        boost_b2 -k -d1 "libs/$library/test" || failed=1
    done
    return $failed
}

build_fmt() {
    unpack fmt fmt
    unpack spdlog spdlog
    configure_cmake fmt build-fmt -DBUILD_SHARED_LIBS=$shared -DFMT_TEST=ON
    build_cmake build-fmt
    run cmake --install build-fmt
    configure_cmake spdlog build -DSPDLOG_BUILD_SHARED=$shared -DSPDLOG_FMT_EXTERNAL=ON -DSPDLOG_BUILD_TESTS=ON \
        -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_FIND_ROOT_PATH="$prefix"
    build_cmake build
}
test_fmt() {
    local failed=0
    if [ "$host_os" = windows ]; then export PATH="$(cygpath -u "$cell")/build-fmt/bin:$(cygpath -u "$prefix")/bin:$(cygpath -u "$cell")/build:$PATH"; fi
    run_ctest build-fmt || failed=1
    run_ctest build || failed=1
    return $failed
}

build_googletest() {
    unpack googletest src
    configure_cmake src build -DBUILD_SHARED_LIBS=$shared -Dgtest_build_tests=ON -Dgmock_build_tests=ON
    build_cmake build
}
test_googletest() {
    if [ "$host_os" = windows ]; then export PATH="$(cygpath -u "$cell")/build/bin:$PATH"; fi
    run_ctest build
}

build_luajit() {
    unpack luajit src
    unpack luajit-tests tests
    local system
    case $os in linux) system=Linux ;; macos) system=Darwin ;; windows) system=Windows ;; esac
    local host_cc=
    if [ -z "$native" ]; then host_cc=${WIDE_HOST_CC:-cc}; fi
    run make -C src -j "$jobs" CC="$CC" ${host_cc:+HOST_CC="$host_cc"} TARGET_AR="$AR rcus" TARGET_STRIP="$STRIP" TARGET_SYS=$system
}
test_luajit() { cd tests/test; run "$cell/src/src/luajit$exe" test.lua; }

build_mp-units() {
    unpack catch2 catch2
    unpack mp-units src
    configure_cmake catch2 build-catch2 -DBUILD_TESTING=OFF -DCMAKE_CXX_STANDARD=23
    build_cmake build -- -k 0-catch2
    run cmake --install build-catch2
    configure_cmake src build -DCMAKE_CXX_STANDARD=23 -DCMAKE_CXX_EXTENSIONS=OFF -DMP_UNITS_API_CONTRACTS=NONE -DMP_UNITS_BUILD_CXX_MODULES=ON -DCMAKE_CXX_SCAN_FOR_MODULES=ON \
        -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_FIND_ROOT_PATH="$prefix"
    build_cmake build -- -k 0
}
test_mp-units() { run_ctest build; }

build_dav1d() {
    unpack dav1d src
    run meson setup build src --cross-file "$tools/meson.ini" --prefix "$prefix" --libdir lib --buildtype release
    run meson compile -C build -j "$jobs"
}
test_dav1d() { run meson test -C build --print-errorlogs; }

build_xz() {
    unpack xz src
    mkdir -p build
    cd build
    configure_autotools ../src/configure
    run make -j "$jobs"
    run make install
    shared_library lzma
}
test_xz() { cd build; run make check -j "$jobs"; }

shared_library() {
    case $os in linux) set -- "lib$1.so*" ;; macos) set -- "lib$1*.dylib" ;; windows) set -- "*$1*.dll" ;; esac
    [ -n "$(find "$prefix" -name "$1")" ] || { echo "no shared library $1 was built"; return 1; }
}

build_libffi() {
    unpack libffi src
    mkdir -p build
    cd build
    configure_autotools ../src/configure
    run make -j "$jobs"
    run make install
    shared_library ffi
}
test_libffi() {
    cd build
    run make check || { find . -name '*.sum' -exec grep -hE '^(FAIL|XPASS|ERROR|UNRESOLVED)' {} + | sort | uniq -c | head -100; return 1; }
    find . -name '*.sum' -exec tail -12 {} +
}

cargo_env() {
    triple=$("$wide/names.sh" rust "$target")
    local under=${triple//-/_}
    local upper=$(echo "$under" | tr 'a-z' 'A-Z')
    export "CC_$under=$CC" "CXX_$under=$CXX" "AR_$under=$tools/ar$([ "$host_os" != windows ] || echo .cmd)" RUSTUP_TOOLCHAIN=stable
    export "CARGO_TARGET_${upper}_LINKER=$tools/cc$([ "$host_os" != windows ] || echo .cmd)"
    export CARGO_HOME=$W/cargo CARGO_TARGET_DIR=$cell/target
    env | grep -E '^(CC_|CXX_|AR_|CARGO)' | sort
}
build_cxx() {
    unpack cxx src
    cargo_env
    cd src
    run cargo test --target "$triple" --no-run -j "$jobs"
    cp Cargo.lock "$cell/result-Cargo.lock"
}
test_cxx() { cargo_env; cd src; run cargo test --target "$triple" -j "$jobs"; }
build_rusqlite() {
    unpack rusqlite src
    cargo_env
    cd src
    run cargo test --features bundled --target "$triple" --no-run -j "$jobs"
    cp Cargo.lock "$cell/result-Cargo.lock"
}
test_rusqlite() { cargo_env; cd src; run cargo test --features bundled --target "$triple" -j "$jobs"; }

go_env() {
    export GOROOT=$W/go GOTOOLCHAIN=local CGO_ENABLED=1 GOFLAGS=-mod=mod
    # Go's own tests run $(go env CC) as one file name, so the compiler is a wrapper here.
    export GOCACHE=$cell/cache GOPATH=$W/gopath CC=$tools/cc CXX=$tools/c++ AR=$tools/ar
    [ "$host_os" != windows ] || export CC=$tools/cc.cmd CXX=$tools/c++.cmd AR=$tools/ar.cmd
    case $os in macos) export GOOS=darwin ;; *) export GOOS=$os ;; esac
    case $arch in x86_64) export GOARCH=amd64 ;; aarch64) export GOARCH=arm64 ;; esac
    go=$W/go/bin/go$exe
    static=
    case $target in *musl) static='-linkmode external -extldflags -static' ;; esac
    if [ "$host_os" = windows ]; then
        GOROOT=$(cygpath -m "$GOROOT") GOCACHE=$(cygpath -m "$GOCACHE") GOPATH=$(cygpath -m "$GOPATH")
    fi
}
build_go() {
    unpack go-sqlite3 src
    go_env
    (cd src && run "$go" vet . || true)
    (cd src && run "$go" test ${static:+-ldflags "$static"} -c -o "$cell/sqlite3.test$exe" .)
    (cd "$GOROOT/src/cmd/cgo/internal/test" && GOFLAGS= run "$go" test ${static:+-ldflags "$static"} -c -o "$cell/cgo.test$exe" .)
}
test_go() {
    go_env
    local failed=0
    (cd src && run "$cell/sqlite3.test$exe") || failed=1
    (cd "$GOROOT/src/cmd/cgo/internal/test" && run "$cell/cgo.test$exe") || failed=1
    (cd "$GOROOT/src/cmd/cgo/internal" && GOFLAGS= run "$go" test ./...) || failed=1
    return $failed
}

build_onetbb() {
    unpack onetbb src
    configure_cmake src build -DTBB_TEST=ON
    build_cmake build
}
test_onetbb() { run_ctest build -j 2; }

build_abseil() {
    unpack abseil src
    unpack googletest googletest
    configure_cmake src build -DABSL_BUILD_TESTING=ON -DBUILD_TESTING=ON -DABSL_LOCAL_GOOGLETEST_DIR="$cell/googletest" \
        -DCMAKE_CXX_STANDARD=17 -DBUILD_SHARED_LIBS=$shared
    build_cmake build
}
test_abseil() {
    if [ "$host_os" = windows ]; then export PATH="$(cygpath -u "$cell")/build/bin:$PATH"; fi
    run_ctest build
}

build_eigen() {
    unpack eigen src
    configure_cmake src build -DBUILD_TESTING=ON -DEIGEN_BUILD_TESTING=ON
    run cmake --build build -j "$jobs" --target buildsmoketests
}
test_eigen() { run_ctest build -L smoketest; }

build_cpython() {
    case $os in windows) unsupported "CPython supports Windows only with MSVC (PCbuild)" ;; esac
    [ "$os" = "$host_os" ] || unsupported "CPython's configure has no cross build from $host_os to $os"
    unpack cpython src
    mkdir -p build
    if [ "$gnu" != "$host_arch-unknown-linux-gnu" ] && [ "$host_os" = linux ] && [ ! -x "$W/buildpython/python" ]; then
        rm -rf "$W/buildpython"
        mkdir "$W/buildpython"
        (cd "$W/buildpython" && CC=gcc "$cell/src/configure" -q && make -s -j "$jobs") > "$cell/buildpython.log" 2>&1 || { tail -20 "$cell/buildpython.log"; return 1; }
    fi
    cd build
    export LLVM_AR=$tools/llvm-ar
    set -- ../src/configure --with-lto=thin --prefix="$prefix"
    if [ -n "$native" ] && [ "$gnu" != "$host_arch-unknown-linux-musl" ]; then
        say CC="$CC"
        run "$@" CC="$CC" CXX="$CXX" AR="$tools/llvm-ar" LLVM_AR="$LLVM_AR"
    else
        run "$@" --build="$host_arch-pc-linux-gnu" --host="$gnu" --with-build-python="$W/buildpython/python" \
            ac_cv_file__dev_ptmx=yes ac_cv_file__dev_ptc=no CC="$CC" CXX="$CXX" AR="$tools/llvm-ar" LLVM_AR="$LLVM_AR" READELF=readelf
    fi
    run make -j "$jobs"
}
test_cpython() { cd build; run make test TESTOPTS="-j$jobs --timeout 600"; }

build_sdl() {
    unpack sdl src
    set --
    case $os in linux) set -- -DSDL_UNIX_CONSOLE_BUILD=ON ;; esac
    if [ -n "$EXTRA_C" ] && [ "$compiler" = tonic ]; then
        set -- "$@" -DCMAKE_C_FLAGS="$EXTRA_C" -DCMAKE_OBJC_FLAGS="$EXTRA_C" -DCMAKE_FRAMEWORK_PATH="$sdk/System/Library/Frameworks" -DCMAKE_FIND_ROOT_PATH="$sdk"
    fi
    configure_cmake src build -DSDL_TESTS=ON "$@"
    build_cmake build
}
test_sdl() {
    export SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy
    if [ "$host_os" = windows ]; then export PATH="$(cygpath -u "$cell")/build:$PATH"; fi
    run_ctest build
}

"${phase}_${project%-shared}"
