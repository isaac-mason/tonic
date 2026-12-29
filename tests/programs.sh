#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
programs=$here/programs
output=${2:-$(mktemp -d)}
mkdir -p "$output"
cd "$output"
output=$PWD

. "$here/host.sh"

wanted() {
    case " ${TONIC_PROGRAMS_TARGETS:-$1} " in
    *" $1 "*) ;;
    *) return 1 ;;
    esac
}

for target in aarch64-ios aarch64-ios-simulator x86_64-linux-android aarch64-linux-android x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-macos.11.0 aarch64-macos.11.0 x86_64-windows-gnu aarch64-windows-gnu; do
    wanted "$target" || continue
    extension=
    case $target in
    *windows*) extension=.exe ;;
    esac
    for program in hello threads; do
        "$tonic" cc -target "$target" -O2 "$programs/$program.c" -o "$program-$target$extension"
        printf '%s %s %s\n' "$target" "$program" "$(digest "$program-$target$extension")"
    done
    "$tonic" c++ -target "$target" -O2 "$programs/cxx.cpp" -o "cxx-$target$extension"
    printf '%s cxx %s\n' "$target" "$(digest "cxx-$target$extension")"
    if [ "$(target_os "$target")" = android ]; then
        "$(command -v python3 || command -v python)" -B "$here/android-cxx.py" "$tonic" "$target"
        printf '%s cxx-shared %s %s %s %s\n' "$target" "$(digest "cxx-shared-$target")" \
            "$(digest "library-$target/libthrow.so")" "$(digest "library-$target/libcatch.so")" "$(digest "library-$target/libc++_shared.so")"
    fi
    (cd "$programs" && "$tonic" cc -target "$target" -O2 -g hello.c -o "$output/hello-debug-$target$extension")
    printf '%s debug %s\n' "$target" "$(digest "hello-debug-$target$extension")"
done

for target in x86_64-linux-android aarch64-linux-android x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu; do
    wanted "$target" || continue
    "$tonic" cc -target "$target" -O2 -fPIC -shared "$programs/library.c" -o "library-$target.so"
    dynamic=
    case $target in
    *musl*) dynamic=-dynamic ;;
    esac
    "$tonic" cc -target "$target" -O2 $dynamic "$programs/use_library.c" "library-$target.so" -o "use-library-$target"
    "$tonic" cc -target "$target" -O2 -fPIE -pie "$programs/hello.c" -o "pie-$target"
    printf '%s library %s %s %s\n' "$target" "$(digest "library-$target.so")" "$(digest "use-library-$target")" "$(digest "pie-$target")"
done

for target in aarch64-ios aarch64-ios-simulator x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu; do
    wanted "$target" || continue
    case $target in
    *-macos | *-ios | *-ios-simulator)
        extension=
        library=library-$target.dylib
        import=$library
        set -- -dynamiclib "-Wl,-install_name,@executable_path/$library"
        ;;
    *)
        extension=.exe
        library=library-$target.dll
        import=$library.a
        set -- -shared "-Wl,--out-implib,$import"
        ;;
    esac
    "$tonic" cc -target "$target" -O2 "$@" "$programs/library.c" -o "$library"
    "$tonic" cc -target "$target" -O2 "$programs/use_library.c" "$import" -o "use-library-$target$extension"
    printf '%s shared %s %s\n' "$target" "$(digest "$library")" "$(digest "use-library-$target$extension")"
done

for target in wasm32-freestanding wasm64-freestanding; do
    "$tonic" cc -target "$target" -O2 "$programs/wasm_hello.c" -o "hello-$target.wasm" -Wl,--export=run
    "$tonic" cc -target "$target" -O2 -matomics -mbulk-memory "$programs/wasm_threads.c" -o "threads-$target.wasm" -Wl,--shared-memory,--import-memory,--max-memory=1048576,--export=work
    printf '%s wasm %s %s\n' "$target" "$(digest "hello-$target.wasm")" "$(digest "threads-$target.wasm")"
done
