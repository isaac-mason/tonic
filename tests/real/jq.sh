jq_target() {
    target=$1
    work=$output/jq/$target
    rm -rf "$work"
    mkdir -p "$work/build"
    bin=$output/tools/$target
    extension=$(extension_of "$target")
    if ! (cd "$work/build" && "$sources/configure" --host="$(triple_of "$target")" --prefix="$work/install" \
        --with-oniguruma=builtin --disable-maintainer-mode --disable-docs --enable-shared --enable-static \
        CC="$bin/cc" AR="$bin/ar" RANLIB="$bin/ranlib" CFLAGS=-O2) > "$work/build.log" 2>&1 ||
        ! make -C "$work/build" -j "$jobs" install >> "$work/build.log" 2>&1; then
        report jq "$target" 1
        return
    fi
    library=$(shared_library "$work/install" jq "$target") || {
        report jq "$target" 1
        return
    }
    if ! "$bin/cc" -O2 -I"$work/install/include" "$root/tests/real/jq.c" "$library" -Wl,-rpath,"$work/install/lib" \
        -o "$work/shared$extension" >> "$work/build.log" 2>&1; then
        report jq "$target" 1
        return
    fi
    cp -R "$sources/tests" "$work/tests"
    status=0
    run_target "$target" "$work" "./shared$extension" > "$work/shared.log" 2>&1 || status=$?
    for test in mantest jqtest shtest utf8test base64test optionaltest onigtest manonigtest; do
        [ $status -eq 0 ] || break
        run_target "$target" "$work" env JQ="$work/install/bin/jq" NO_VALGRIND=1 sh "tests/$test" < /dev/null > "$work/$test.log" 2>&1 || status=$?
    done
    report jq "$target" $status
}
