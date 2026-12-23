target_env() {
    local target=$1 compiler=$2 arch os d wine triple_options cxx_options
    arch=${target%%-*}
    os=$(os_of "$target")
    d=$W/tools/$compiler-$target
    mkdir -p "$d"
    EXTRA_C=
    LD_FOR_LIBTOOL=
    NM=nm
    STRIP=:
    OBJDUMP=objdump
    WINDRES=
    MESON_RC=
    RUN_LIBRARIES=
    if [ "$compiler" = tonic ]; then
        if [ "$os" = macos ] && [ "$host_os" = macos ] && [ -n "$WIDE_SDK" ]; then
            sdk=$(xcrun --show-sdk-path)
            EXTRA_C="-isysroot $sdk -F$sdk/System/Library/Frameworks -idirafter $sdk/usr/include"
        fi
        CC="$TONIC cc -target $target${EXTRA_C:+ $EXTRA_C}${WIDE_TONIC_FLAGS:+ $WIDE_TONIC_FLAGS}"
        CXX="$TONIC c++ -target $target${EXTRA_C:+ $EXTRA_C}${WIDE_TONIC_FLAGS:+ $WIDE_TONIC_FLAGS}"
        AR="$TONIC ar"
        RANLIB="$TONIC ranlib"
        DLLTOOL="$TONIC dlltool"
        OBJCOPY="$TONIC objcopy"
        MESON_RC="'$TONIC', 'rc'"
        case $target in
        x86_64-windows*) LD_FOR_LIBTOOL="$TONIC ld.lld -m i386pep" ;;
        aarch64-windows*) LD_FOR_LIBTOOL="$TONIC ld.lld -m arm64pe" ;;
        esac
        # tonic has no windres; llvm-mingw's stands in and is recorded as an added tool.
        [ "$os" != windows ] || WINDRES=$M/bin/$arch-w64-mingw32-windres$exe
        TOOLCHAIN="-DCMAKE_TOOLCHAIN_FILE=$TONIC_ROOT/cmake/tonic.cmake -DTONIC_EXECUTABLE=$TONIC -DTONIC_TARGET=$target"
        LLVM_AR="$TONIC ar"
    else
        case $os in
        windows)
            CC=$M/bin/$arch-w64-mingw32-clang$exe
            CXX=$M/bin/$arch-w64-mingw32-clang++$exe
            tool=$M/bin/llvm-
            WINDRES=$M/bin/$arch-w64-mingw32-windres$exe
            RUN_LIBRARIES=$M/$arch-w64-mingw32/bin
            ;;
        *)
            triple_options=
            cxx_options=
            case $target in
            $host_arch-linux-gnu)
                triple_options="-fuse-ld=lld"
                cxx_options="-stdlib=libc++"
                triple_options="$triple_options ${WIDE_CLANG_FLAGS:-}"
                RUN_LIBRARIES=$(dirname "$(find "$L/lib" -name 'libc++.so.1' | head -1)")
                cxx_options="$cxx_options -Wl,-rpath,$RUN_LIBRARIES"
                # clang with a hidden libc++ in every image, as tonic builds: shows which failures come from that choice alone.
                [ "$compiler" != clang-private ] || cxx_options='-stdlib=libc++ -static-libstdc++ $-Wl,-Bstatic $-lc++abi $-Wl,-Bdynamic $-Wl,--exclude-libs,ALL'
                ;;
            *-linux-gnu) triple_options="--target=$arch-linux-gnu -fuse-ld=lld" ;;
            *-linux-musl) triple_options="--target=$arch-alpine-linux-musl --sysroot=$W/alpine-$arch -fuse-ld=lld" ;;
            *-macos) triple_options="--target=$([ "$arch" = aarch64 ] && echo arm64 || echo x86_64)-apple-macos15.0 -isysroot $(xcrun --show-sdk-path)" ;;
            esac
            printf '%s\n' $triple_options > "$d/c.cfg"
            printf '%s\n' $triple_options $cxx_options > "$d/cxx.cfg"
            CC="$L/bin/clang --config=$d/c.cfg"
            CXX="$L/bin/clang++ --config=$d/cxx.cfg"
            tool=$L/bin/llvm-
            ;;
        esac
        if [ "$os" = macos ]; then
            AR=ar RANLIB=ranlib LLVM_AR=ar
        else
            AR=${tool}ar$exe
            RANLIB=${tool}ranlib$exe
            LLVM_AR=$AR
            NM=${tool}nm$exe
            STRIP=${tool}strip$exe
            OBJCOPY=${tool}objcopy$exe
            OBJDUMP=${tool}objdump$exe
            DLLTOOL=${tool}dlltool$exe
        fi
        MESON_RC="'$WINDRES'"
        clang_toolchain "$d/toolchain.cmake" "$target"
        TOOLCHAIN="-DCMAKE_TOOLCHAIN_FILE=$d/toolchain.cmake"
    fi
    wrapper "$d/cc" "$CC"
    wrapper "$d/c++" "$CXX"
    wrapper "$d/ar" "$AR"
    wrapper "$d/llvm-ar" "$LLVM_AR"
    wrapper "$d/ranlib" "$RANLIB"
    tools=$d
    meson_file "$d/meson.ini" "$target"
}

wrapper() {
    printf '#!/bin/sh\nexec %s "$@"\n' "$2" > "$1"
    chmod +x "$1"
    [ "$host_os" != windows ] || printf '@echo off\r\n%s %%*\r\n' "$2" > "$1.cmd"
}

list() {
    local word result=
    for word in $1; do result="$result${result:+, }'$word'"; done
    echo "[$result]"
}

meson_file() {
    local system=$(os_of "$2") arch=${2%%-*}
    [ "$system" != macos ] || system=darwin
    {
        echo '[binaries]'
        echo "c = $(list "$CC")"
        echo "cpp = $(list "$CXX")"
        echo "ar = $(list "$AR")"
        [ "$STRIP" = : ] || echo "strip = $(list "$STRIP")"
        [ "$system" != windows ] || echo "windres = [$MESON_RC]"
        printf '\n[host_machine]\nsystem = "%s"\ncpu_family = "%s"\ncpu = "%s"\nendian = "little"\n' "$system" "$arch" "$arch" | tr '"' "'"
    } > "$1"
}

clang_toolchain() {
    local system processor=${2%%-*} cross=
    case $(os_of "$2") in linux) system=Linux ;; macos) system=Darwin ;; windows) system=Windows ;; esac
    case $2 in aarch64-macos) processor=arm64 ;; aarch64-windows*) processor=ARM64 ;; x86_64-windows*) processor=AMD64 ;; esac
    if [ "$(os_of "$2")" != "$host_os" ] || [ "${2%%-*}" != "$host_arch" ]; then cross=1; fi
    {
        if [ -n "$cross" ]; then
            echo "set(CMAKE_SYSTEM_NAME $system)"
            echo "set(CMAKE_SYSTEM_PROCESSOR $processor)"
        fi
        echo "set(CMAKE_C_COMPILER \"$(echo "$CC" | tr ' ' ';')\")"
        echo "set(CMAKE_CXX_COMPILER \"$(echo "$CXX" | tr ' ' ';')\")"
        echo "set(CMAKE_ASM_COMPILER \"$(echo "$CC" | tr ' ' ';')\")"
        if [ "$system" != Darwin ]; then
            echo "set(CMAKE_AR \"$AR\" CACHE FILEPATH \"\")"
            echo "set(CMAKE_RANLIB \"$RANLIB\" CACHE FILEPATH \"\")"
        fi
        [ -z "$WINDRES" ] || echo "set(CMAKE_RC_COMPILER \"$WINDRES\")"
        if [ -n "$cross" ]; then
            echo 'set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)'
            for kind in LIBRARY INCLUDE PACKAGE; do echo "set(CMAKE_FIND_ROOT_PATH_MODE_$kind ONLY)"; done
        fi
    } > "$1"
}
