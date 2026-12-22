curl_target() {
    target=$1
    work=$output/curl/$target
    case $target in
    *-linux-*)
        libraries="$python -B $root/tests/image.py"
        needed='needed=.*libcurl\.so'
        ;;
    *-macos*)
        libraries='otool -L'
        needed='libcurl\..*dylib'
        ;;
    *)
        printf 'curl %s unsupported\n' "$target"
        return
        ;;
    esac
    rm -rf "$work"
    mkdir -p "$work/autotools"
    bin=$output/tools/$target
    options=$(sdk_options "$target")
    sdk=$(host_sdk "$target")
    build_machine=
    if [ -n "$sdk" ] && [ "$target" != "$host_arch-macos" ]; then build_machine=--build=$(triple_of "$host_arch-macos"); fi
    if ! (cd "$work/autotools" && "$sources/configure" $build_machine --host="$(triple_of "$target")" --prefix="$work/install-autotools" \
        --enable-shared --enable-static --without-ssl --without-libpsl --without-zlib --without-brotli --without-zstd \
        --without-libidn2 --without-nghttp2 --without-librtmp --without-ca-bundle --without-ca-path --disable-ldap --disable-docs \
        PKG_CONFIG=false CC="$bin/cc$options" AR="$bin/ar" RANLIB="$bin/ranlib") > "$work/build.log" 2>&1 ||
        ! make -C "$work/autotools" -j "$jobs" install >> "$work/build.log" 2>&1 ||
        ! shared_library "$work/install-autotools" curl "$target" > /dev/null; then
        report curl "$target" 1
        return
    fi
    if ! cmake -S "$sources" -B "$work/cmake" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
        -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$work/install-cmake" -DCMAKE_INSTALL_RPATH="$work/install-cmake/lib" -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_C_FLAGS="$options" -DCMAKE_FRAMEWORK_PATH="${sdk:+$sdk/System/Library/Frameworks}" -DCMAKE_FIND_ROOT_PATH="$sdk" \
        -DBUILD_SHARED_LIBS=ON -DBUILD_STATIC_LIBS=ON -DCURL_ENABLE_SSL=OFF -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF \
        -DCURL_ZLIB=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DUSE_LIBIDN2=OFF -DUSE_NGHTTP2=OFF -DCURL_DISABLE_LDAP=ON \
        -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF \
        -DBUILD_TESTING=OFF -DCURL_USE_PKGCONFIG=OFF >> "$work/build.log" 2>&1 ||
        ! cmake --build "$work/cmake" --target install -j "$jobs" >> "$work/build.log" 2>&1 ||
        ! shared_library "$work/install-cmake" curl "$target" > /dev/null ||
        ! "$python" -B "$root/tests/real/compare-config.py" "$work/autotools/lib/curl_config.h" "$work/cmake/lib/curl_config.h" \
            >> "$work/build.log" 2>&1; then
        report curl "$target" 1
        return
    fi
    printf 'tonic\n' > "$work/input"
    status=0
    for build in autotools cmake; do
        program=$work/install-$build/bin/curl
        $libraries "$program" > "$work/image-$build.log" 2>&1 || status=1
        grep -q "$needed" "$work/image-$build.log" || status=1
    done
    for build in autotools cmake; do
        program=$work/install-$build/bin/curl
        [ $status -eq 0 ] || break
        run_target "$target" "$work" "$program" --fail --silent --show-error "file://$work/input" -o "$work/output-$build" \
            > "$work/run-$build.log" 2>&1 || status=$?
        [ $status -eq 0 ] || break
        cmp "$work/input" "$work/output-$build" > "$work/run-$build.log" 2>&1 || status=1
    done
    report curl "$target" $status
}
