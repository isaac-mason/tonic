#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
. "$root/tests/host.sh"
targets=${TONIC_CMAKE_TARGETS:-"x86_64-linux-musl x86_64-linux-gnu x86_64-windows-gnu x86_64-linux-none wasm32-freestanding x86_64-w64-mingw32 arm64-linux-musl"}
if [ -z "${TONIC_CMAKE_TARGETS:-}" ]; then
    case $host_os in
    macos) native=$host_arch-macos ;;
    linux) native=$host_arch-linux-musl ;;
    windows) native=$host_arch-windows-gnu ;;
    esac
    case " $targets " in
    *" $native "*) ;;
    *) targets="$targets $native" ;;
    esac
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [ "$host_os" = windows ]; then
    root=$(cygpath -am "$root")
    tonic=$(cygpath -am "$tonic")
    work=$(cygpath -am "$work")
fi

cat > "$work/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(checks C)
include(CheckCSourceCompiles)
include(CheckFunctionExists)
include(CheckIncludeFile)
include(CheckLibraryExists)

function(expect name expected)
    if((expected AND NOT ${name}) OR (NOT expected AND ${name}))
        message(SEND_ERROR "${TONIC_TARGET}: ${name} is '${${name}}', expected ${expected}")
    endif()
endfunction()

foreach(tool AR RANLIB OBJCOPY DLLTOOL)
    string(TOLOWER "${tool}" name)
    if(NOT CMAKE_${tool} MATCHES "/CMakeFiles/tonic-${name}(\\.cmd)?$")
        message(SEND_ERROR "${TONIC_TARGET}: CMAKE_${tool} is ${CMAKE_${tool}}")
    endif()
endforeach()
if(WIN32)
    enable_language(RC)
    add_executable(resource main.c resource.rc)
endif()

set(native TRUE)
if(CMAKE_CROSSCOMPILING)
    set(native FALSE)
endif()
list(APPEND CMAKE_SYSTEM_PREFIX_PATH "${CMAKE_SOURCE_DIR}/system")
foreach(place prefix root system)
    find_package(tonic_${place} CONFIG QUIET)
    find_library(${place}_LIBRARY tonic_${place})
    find_path(${place}_INCLUDE tonic_${place}.h)
endforeach()
expect(tonic_prefix_FOUND ${native})
expect(prefix_LIBRARY ${native})
expect(prefix_INCLUDE ${native})
expect(tonic_root_FOUND TRUE)
expect(root_LIBRARY TRUE)
expect(root_INCLUDE TRUE)
expect(tonic_system_FOUND FALSE)
expect(system_LIBRARY FALSE)
expect(system_INCLUDE FALSE)

add_library(answer STATIC answer.c)
check_include_file(tonic_missing.h HAVE_MISSING_H)
expect(HAVE_MISSING_H FALSE)
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    return()
endif()

set(hosted TRUE)
if(TONIC_TARGET MATCHES "-linux-none")
    set(hosted FALSE)
endif()
set(linux FALSE)
set(macos FALSE)
set(windows FALSE)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(linux ${hosted})
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64)$")
        message(SEND_ERROR "${TONIC_TARGET}: CMAKE_SYSTEM_PROCESSOR is ${CMAKE_SYSTEM_PROCESSOR}")
    endif()
elseif(APPLE)
    set(macos TRUE)
elseif(WIN32)
    set(windows TRUE)
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|ARM64)$")
        message(SEND_ERROR "${TONIC_TARGET}: CMAKE_SYSTEM_PROCESSOR is ${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    if(CMAKE_HOST_WIN32 AND CMAKE_SYSTEM_PROCESSOR STREQUAL CMAKE_HOST_SYSTEM_PROCESSOR)
        expect(CMAKE_CROSSCOMPILING FALSE)
    endif()
endif()

check_function_exists(puts HAVE_PUTS)
check_function_exists(tonic_missing_function HAVE_MISSING_FUNCTION)
check_function_exists(memfd_create HAVE_MEMFD_CREATE)
check_function_exists(kqueue HAVE_KQUEUE)
check_function_exists(_beginthreadex HAVE_BEGINTHREADEX)
check_library_exists(m cos "" HAVE_LIBM)
check_library_exists(tonic_missing_library puts "" HAVE_MISSING_LIBRARY)
check_library_exists(m tonic_missing_function "" HAVE_MISSING_IN_LIBM)
check_include_file(stdio.h HAVE_STDIO_H)
check_c_source_compiles("int main(void) { return 0; }" LINKS_MAIN)
check_c_source_compiles("int tonic_missing_function(void); int main(void) { return tonic_missing_function(); }" LINKS_UNDEFINED)
expect(HAVE_PUTS ${hosted})
expect(HAVE_MISSING_FUNCTION FALSE)
expect(HAVE_MEMFD_CREATE ${linux})
expect(HAVE_KQUEUE ${macos})
expect(HAVE_BEGINTHREADEX ${windows})
expect(HAVE_LIBM ${hosted})
expect(HAVE_MISSING_LIBRARY FALSE)
expect(HAVE_MISSING_IN_LIBM FALSE)
expect(HAVE_STDIO_H ${hosted})
expect(LINKS_MAIN TRUE)
expect(LINKS_UNDEFINED FALSE)
EOF
echo 'int answer(void) { return 42; }' > "$work/answer.c"
echo 'int main(void) { return 0; }' > "$work/main.c"
echo '1 RCDATA { 42 }' > "$work/resource.rc"
for place in prefix root/packages system; do
    name=tonic_${place%/*}
    mkdir -p "$work/$place/lib/cmake/$name" "$work/$place/include"
    : > "$work/$place/lib/lib$name.a"
    : > "$work/$place/include/$name.h"
    : > "$work/$place/lib/cmake/$name/${name}Config.cmake"
done

failed=0
for target in $targets; do
    if cmake -G Ninja -S "$work" -B "$work/$target" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
        -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" -DCMAKE_FIND_ROOT_PATH="$work/root" \
        -DCMAKE_PREFIX_PATH="$work/prefix;/packages" > "$work/log" 2>&1 &&
        cmake --build "$work/$target" >> "$work/log" 2>&1; then
        echo "$target cmake checks passed"
    else
        failed=1
        cat "$work/log" >&2
        echo "$target cmake checks failed"
    fi
done

mkdir "$work/language"
cat > "$work/language/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.13)
project(language CXX)
set_source_files_properties(main.c PROPERTIES LANGUAGE CXX)
add_executable(language main.c)
EOF
echo '#include <string>
int main() { return std::string().size(); }' > "$work/language/main.c"
if cmake -G Ninja -S "$work/language" -B "$work/language/build" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
    -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET=x86_64-linux-musl > "$work/log" 2>&1 &&
    cmake --build "$work/language/build" >> "$work/log" 2>&1; then
    echo "a C source is C++ where the project says so"
else
    failed=1
    cat "$work/log" >&2
    echo "a C source is not C++ where the project says so"
fi

mkdir "$work/tools"
cat > "$work/tools/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(tools NONE)
foreach(tool AR RANLIB OBJCOPY DLLTOOL RC_COMPILER)
    if(NOT CMAKE_${tool} STREQUAL "${USER_DIRECTORY}/${tool}")
        message(SEND_ERROR "the user's CMAKE_${tool} became ${CMAKE_${tool}}")
    endif()
endforeach()
EOF
set --
for tool in AR RANLIB OBJCOPY DLLTOOL RC_COMPILER; do set -- "$@" -DCMAKE_$tool="$work/tools/$tool"; done
if cmake -G Ninja -S "$work/tools" -B "$work/tools/build" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
    -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET=x86_64-windows-gnu -DUSER_DIRECTORY="$work/tools" "$@" > "$work/log" 2>&1; then
    echo "the user's tools are kept"
else
    failed=1
    cat "$work/log" >&2
    echo "the user's tools are not kept"
fi

if [ "$host_os" = macos ]; then
    mkdir -p "$work/sdk" "$work/machine/bin" "$work/machine/lib" "$work/user/lib"
    : > "$work/machine/lib/libtonic_machine.a"
    : > "$work/user/lib/libtonic_user.a"
    printf '#!/bin/sh\necho "%s"\n' "$work/machine" > "$work/machine/bin/brew"
    chmod +x "$work/machine/bin/brew"
    echo 'set(USER_FILE_WAS_READ TRUE)' > "$work/sdk/user.cmake"
    cat > "$work/sdk/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(sdk C)
find_package(ZLIB)
find_library(CORE_FOUNDATION CoreFoundation)
find_library(MACHINE tonic_machine)
find_library(USER tonic_user)
foreach(name ZLIB_LIBRARY ZLIB_INCLUDE_DIR CORE_FOUNDATION)
    string(FIND "${${name}}" "${SDK}/" position)
    if(NAMED AND NOT position EQUAL 0)
        message(SEND_ERROR "${name} is ${${name}}, which is not in ${SDK}")
    elseif(NOT NAMED AND ${name})
        message(SEND_ERROR "${name} is ${${name}}, but no SDK was named")
    endif()
endforeach()
if(MACHINE)
    message(SEND_ERROR "found ${MACHINE} of this machine")
endif()
if(NOT USER)
    message(SEND_ERROR "did not find the library in the user's folder")
endif()
if(NOT USER_FILE_WAS_READ)
    message(SEND_ERROR "did not read the user's CMAKE_PROJECT_INCLUDE")
endif()
EOF
    for target in aarch64-macos x86_64-macos; do
        for named in ON OFF; do
            sdk=$(host_sdk "$target")
            set --
            if [ $named = ON ]; then set -- -DCMAKE_OSX_SYSROOT="$sdk"; fi
            if PATH="$work/machine/bin:$PATH" cmake -G Ninja -S "$work/sdk" -B "$work/sdk/$target-$named" \
                -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" \
                -DCMAKE_PREFIX_PATH="$work/user" -DCMAKE_FIND_ROOT_PATH="$work/user" -DCMAKE_PROJECT_INCLUDE="$work/sdk/user.cmake" \
                -DSDK="$sdk" -DNAMED=$named "$@" > "$work/log" 2>&1; then
                echo "$target finds the libraries of a named SDK only: $named"
            else
                failed=1
                cat "$work/log" >&2
                echo "$target does not search a named SDK correctly: $named"
            fi
        done
    done
fi
exit $failed
