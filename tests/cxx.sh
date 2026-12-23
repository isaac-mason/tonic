#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
programs=$here/programs
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd)
. "$here/host.sh"
targets=${TONIC_CXX_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu"}
shared_out="library caught=3
program caught=4"
atomics_out="atomics wide=80000 pair=80000,80000 torn=0"
failed=0
passed=
python=$(command -v python3 || command -v python)

build() {
    name=$1
    shift
    if ! "$tonic" "$@" > "$output/$name-$target.log" 2>&1; then
        printf '%s %s failed(link)\n' "$target" "$name"
        cat "$output/$name-$target.log"
        failed=1
        return 1
    fi
}

precompile() {
    module=$1
    shift
    if ! "$tonic" c++ -target "$target" -print-file-name=libc++.modules.json > "$output/manifest" 2> "$output/$module-$target.log" ||
        ! "$python" -B "$here/module_sources.py" "$(tr -d '\r' < "$output/manifest")" "$module" > "$output/sources" 2>> "$output/$module-$target.log"; then
        printf '%s %s failed(sources)\n' "$target" "$module"
        cat "$output/$module-$target.log"
        failed=1
        return 1
    fi
    tr -d '\r' < "$output/sources" > "$output/source-lines"
    while IFS= read -r argument; do set -- "$@" "$argument"; done < "$output/source-lines"
    build "$module" c++ -target "$target" -std=c++23 -Wno-reserved-module-identifier --precompile "$@" -o "$module-$target.pcm"
}

run() {
    status=0
    run_target "$target" "$output" "./$2" > "$output/$1-$target.out" 2>&1 || status=$?
    if [ "$status" -eq 77 ]; then
        printf '%s %s built\n' "$target" "$1"
        return 1
    fi
    actual=$(tr -d '\r' < "$output/$1-$target.out")
}

report() {
    if [ "$2" = 1 ]; then
        printf '%s %s passed\n' "$target" "$1"
        passed="$passed $target/$1"
    else
        printf '%s %s failed(%s)\n' "$target" "$1" "$status"
        cat "$output/$1-$target.out"
        failed=1
    fi
}

expect_output() {
    run "$1" "$2" || return 0
    good=0
    if [ "$status" -eq 0 ] && [ "$actual" = "$3" ]; then good=1; fi
    report "$1" "$good"
}

expect_image() {
    image=$("$python" -B "$here/image.py" "$2" | tr -d '\r')
    case $image in
    $3) return 0 ;;
    esac
    printf '%s %s failed(%s)\n' "$target" "$1" "$image"
    failed=1
    return 1
}

expect_trap() {
    run "$1" "$2" || return 0
    case $target in
    aarch64-linux-* | aarch64-macos*) trap_status=133 ;;
    *) trap_status=132 ;;
    esac
    good=0
    if [ "$status" -eq "$trap_status" ] && ! grep -q unchecked "$output/$1-$target.out"; then good=1; fi
    report "$1" "$good"
}

expect_assertion() {
    run "$1" "$2" || return 0
    good=0
    if [ "$status" -ne 0 ] && ! grep -q unchecked "$output/$1-$target.out" && grep -q "$3" "$output/$1-$target.out"; then good=1; fi
    report "$1" "$good"
}

cd "$output"
for target in $targets; do
    extension=
    dynamic=
    library=cxx-library-$target.so
    consumer=$library
    set -- "-Wl,-soname,$library"
    case $target in
    *-linux-musl*) dynamic=-dynamic ;;
    *-macos*)
        library=cxx-library-$target.dylib
        consumer=$library
        set -- "-Wl,-install_name,@executable_path/$library"
        ;;
    *-windows*)
        extension=.exe
        library=cxx-library-$target.dll
        consumer=cxx-library-$target.dll.a
        set -- "-Wl,--out-implib,$consumer"
        ;;
    esac
    rpath=
    case $target in
    *-linux-*) rpath='-Wl,-rpath,$ORIGIN' ;;
    esac

    if build shared-library c++ -target "$target" -O2 -fPIC -shared "$programs/cxx_library.cpp" -o "$library" "$@" &&
        build shared c++ -target "$target" -O2 $dynamic $rpath "$programs/use_cxx_library.cpp" "$consumer" -o "shared-$target$extension"; then
        expect_output shared "shared-$target$extension" "$shared_out"
    fi

    case $target in
    *-linux-*)
        if build pie c++ -target "$target" -O2 -fPIE -pie "$programs/use_cxx_library.cpp" "$programs/cxx_library.cpp" -o "pie-$target"; then
            if expect_image pie "pie-$target" 'elf DYN * textrel=no'; then
                expect_output pie "pie-$target" "$shared_out"
            fi
        fi
        if [ -n "$dynamic" ] && build pie-dynamic c++ -target "$target" -O2 -fPIE -pie $dynamic $rpath "$programs/use_cxx_library.cpp" "$library" -o "pie-dynamic-$target"; then
            if expect_image pie-dynamic "pie-dynamic-$target" "elf DYN interpreter=/lib/ld-musl-*$library* textrel=no"; then
                expect_output pie-dynamic "pie-dynamic-$target" "$shared_out"
            fi
        fi
        ;;
    esac

    if build unhardened c++ -target "$target" -O2 -Werror "$programs/hardening.cpp" -o "unhardened-$target$extension"; then
        expect_output unhardened "unhardened-$target$extension" unchecked
    fi
    for mode in FAST EXTENSIVE; do
        if build "hardening-$mode" c++ -target "$target" -O2 -Werror "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_$mode" "$programs/hardening.cpp" -o "hardening-$mode-$target$extension"; then
            expect_trap "hardening-$mode" "hardening-$mode-$target$extension"
        fi
    done
    if build hardening-warnings c++ -target "$target" -O2 -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST "$programs/hardening.cpp" -o "hardening-warnings-$target$extension"; then
        expect_trap hardening-warnings "hardening-warnings-$target$extension"
    fi
    if build hardening-DEBUG c++ -target "$target" -O2 -Werror -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_DEBUG "$programs/hardening.cpp" -o "hardening-DEBUG-$target$extension"; then
        expect_assertion hardening-DEBUG "hardening-DEBUG-$target$extension" 'vector\[\] index out of bounds'
    fi

    set -- "-fmodule-file=std=std-$target.pcm" "-fmodule-file=std.compat=std.compat-$target.pcm"
    if precompile std && precompile std.compat "$1" &&
        build import-std c++ -target "$target" -std=c++23 "$@" "$programs/import_std.cpp" "std-$target.pcm" "std.compat-$target.pcm" -o "import-std-$target$extension"; then
        expect_output import-std "import-std-$target$extension" "[1, 2, 3] 4"
    fi
    if build modules-driver c++ -target "$target" -std=c++23 -Werror -fmodules-driver "-fmodules-cache-path=modules-$target" "$programs/import_std.cpp" -o "modules-driver-$target$extension"; then
        expect_output modules-driver "modules-driver-$target$extension" "[1, 2, 3] 4"
    fi
    if build modules-driver-headers c++ -target "$target" -O2 -Werror -fmodules-driver "-fmodules-cache-path=modules-$target" -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST "$programs/hardening.cpp" -o "modules-driver-headers-$target$extension"; then
        expect_trap modules-driver-headers "modules-driver-headers-$target$extension"
    fi

    if build atomics cc -target "$target" -O2 -Wno-atomic-alignment "$programs/atomics.c" -latomic -o "atomics-$target$extension"; then
        expect_output atomics "atomics-$target$extension" "$atomics_out"
    fi
done
wanted="shared unhardened hardening-FAST hardening-EXTENSIVE hardening-warnings hardening-DEBUG import-std modules-driver modules-driver-headers atomics"
if [ "$host_os" = linux ]; then wanted="$wanted pie"; fi
require_native "$passed" $wanted || failed=1
if [ "$host_os" = linux ]; then "$here/thread-exit.sh" "$tonic" "$output/thread-exit" || failed=1; fi
exit $failed
