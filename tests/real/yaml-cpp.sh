yaml_cpp_target() {
    target=$1
    work=$output/yaml-cpp/$target
    rm -rf "$work"
    mkdir -p "$work"
    if ! cmake -S "$sources" -B "$work/build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
        -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$work/bin" -DCMAKE_LIBRARY_OUTPUT_DIRECTORY="$work/bin" \
        -DYAML_BUILD_SHARED_LIBS=ON -DYAML_CPP_BUILD_TESTS=ON -DYAML_CPP_BUILD_TOOLS=OFF \
        -DYAML_CPP_FORMAT_SOURCE=OFF -DCMAKE_CXX_FLAGS=-Wno-c++11-narrowing > "$work/build.log" 2>&1 ||
        ! cmake --build "$work/build" --target yaml-cpp-tests -j "$jobs" >> "$work/build.log" 2>&1 ||
        ! shared_library "$work" yaml-cpp "$target" > /dev/null; then
        report yaml-cpp "$target" 1
        return
    fi
    program=./yaml-cpp-tests$(extension_of "$target")
    excluded=
    case $(target_os "$target") in
    linux | macos) excluded=NodeTest.StdArrayWrongSize ;;
    esac
    status=0
    run_target "$target" "$work/bin" "$program" "--gtest_filter=*${excluded:+-$excluded}" > "$work/test.log" 2>&1 || status=$?
    if [ $status -eq 0 ] && [ -n "$excluded" ]; then
        run_target "$target" "$work/bin" "$program" "--gtest_filter=$excluded" > "$work/excluded.log" 2>&1 || status=$?
        if [ $status -eq 1 ] && grep -q "^\[  FAILED  \] $excluded" "$work/excluded.log"; then
            status=0
        else
            echo "real: $excluded is excluded because exceptions do not match across shared libraries, but it exited with $status" >> "$work/excluded.log"
            status=1
        fi
    fi
    report yaml-cpp "$target" $status
}
