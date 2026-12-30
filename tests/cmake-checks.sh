#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
. "$root/tests/host.sh"
android="aarch64-linux-android x86_64-linux-android aarch64-linux-android.30 aarch64-linux-android.31 x86_64-linux-android.31"
targets=${TONIC_CMAKE_TARGETS:-"x86_64-linux-musl x86_64-linux-gnu x86_64-windows-gnu x86_64-linux-none wasm32-freestanding x86_64-w64-mingw32 arm64-linux-musl $android"}
case $host_os in
macos) native=$host_arch-macos ;;
linux) native=$host_arch-linux-musl ;;
windows) native=$host_arch-windows-gnu ;;
esac
if [ -z "${TONIC_CMAKE_TARGETS:-}" ]; then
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
    work=$(cygpath -alm "$work")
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

foreach(tool AR RANLIB OBJCOPY DLLTOOL STRIP INSTALL_NAME_TOOL)
    string(TOLOWER "${tool}" name)
    if(NOT CMAKE_${tool} MATCHES "/CMakeFiles/tonic-${name}(\\.exe)?$")
        message(SEND_ERROR "${TONIC_TARGET}: CMAKE_${tool} is ${CMAKE_${tool}}")
    endif()
endforeach()
execute_process(COMMAND "${CMAKE_C_COMPILER}" -E -dM "${CMAKE_SOURCE_DIR}/main.c"
    OUTPUT_VARIABLE macros ERROR_VARIABLE errors RESULT_VARIABLE status)
if(status OR (WIN32 AND NOT macros MATCHES "define _WIN32 ") OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT macros MATCHES "define __linux__ "))
    message(SEND_ERROR "${TONIC_TARGET}: CMAKE_C_COMPILER alone is no compiler for the target: ${errors}")
endif()
get_filename_component(tonic_directory "${TONIC_EXECUTABLE}" REALPATH)
get_filename_component(tonic_directory "${tonic_directory}" DIRECTORY)
set(beside CMAKE_C_COMPILER_CLANG_SCAN_DEPS)
if(NOT APPLE)
    list(APPEND beside CMAKE_LINKER)
endif()
foreach(tool IN LISTS beside)
    get_filename_component(directory "${${tool}}" DIRECTORY)
    get_filename_component(directory "${directory}" REALPATH)
    if(NOT directory STREQUAL tonic_directory)
        message(SEND_ERROR "${TONIC_TARGET}: ${tool} is not the one beside tonic: ${${tool}}")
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

if(TONIC_TARGET MATCHES "-linux-android")
    enable_language(CXX)
    foreach(flag ANDROID CMAKE_CROSSCOMPILING UNIX ANDROID_PIE ANDROID_COMPILER_IS_CLANG ANDROID_FUNCTION_LEVEL_LINKING ANDROID_NO_UNDEFINED)
        expect(${flag} TRUE)
    endforeach()
    if(TONIC_TARGET MATCHES "^aarch64")
        set(abi arm64-v8a)
        set(arch arm64)
        set(cpu aarch64)
        expect(ARM64_V8A TRUE)
    else()
        set(abi x86_64)
        set(arch x86_64)
        set(cpu x86_64)
        expect(X86_64 TRUE)
    endif()
    set(api 29)
    if(EXPECT_API)
        set(api "${EXPECT_API}")
    elseif(TONIC_TARGET MATCHES "android[.]([0-9]+)$")
        set(api "${CMAKE_MATCH_1}")
    endif()
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Android" OR NOT CMAKE_SYSTEM_VERSION STREQUAL "1" OR
       NOT CMAKE_SYSTEM_PROCESSOR STREQUAL cpu OR NOT ANDROID_ABI STREQUAL abi OR
       NOT CMAKE_ANDROID_ARCH_ABI STREQUAL abi OR NOT CMAKE_ANDROID_ARCH STREQUAL arch OR
       NOT ANDROID_ARCH_NAME STREQUAL arch OR NOT ANDROID_NDK_ABI_NAME STREQUAL abi OR
       NOT ANDROID_PLATFORM STREQUAL "android-${api}" OR NOT ANDROID_PLATFORM_LEVEL STREQUAL api OR
       NOT ANDROID_NATIVE_API_LEVEL STREQUAL api OR NOT ANDROID_STL STREQUAL EXPECT_STL OR
       NOT CMAKE_ANDROID_STL_TYPE STREQUAL EXPECT_STL OR NOT ANDROID_TOOLCHAIN STREQUAL "clang" OR
       NOT ANDROID_TOOLCHAIN_NAME STREQUAL "${cpu}-linux-android-clang" OR
       NOT ANDROID_LLVM_TRIPLE STREQUAL "${cpu}-none-linux-android${api}" OR
       (NOT EXPECT_NDK AND (DEFINED ANDROID_NDK OR DEFINED CMAKE_ANDROID_NDK)))
        message(SEND_ERROR "${TONIC_TARGET}: wrong Android platform ${ANDROID_ABI} ${ANDROID_PLATFORM} ${ANDROID_STL}")
    endif()
    check_c_source_compiles("#if !defined(ANDROID) || __ANDROID_API__ != ${api}\n#error wrong API\n#endif\nint main(void) { return 0; }" RIGHT_API)
    expect(RIGHT_API TRUE)
    check_c_source_compiles("#include <math.h>\nint main(int count, char **words) { return (int)cos(count); }" LINKS_COS)
    expect(LINKS_COS TRUE)
    find_library(log_library log)
    find_library(icu_library icu)
    find_library(missing_library tonic_missing)
    find_package(ZLIB)
    set(has_icu FALSE)
    if(api GREATER_EQUAL 31)
        set(has_icu TRUE)
    endif()
    expect(log_library TRUE)
    expect(icu_library ${has_icu})
    expect(missing_library FALSE)
    expect(ZLIB_FOUND TRUE)
    add_library(phone SHARED answer.c phone.cpp)
    target_link_libraries(phone PRIVATE "${log_library}" ZLIB::ZLIB)
    set_target_properties(phone PROPERTIES VERSION 2.1 SOVERSION 2)
    if(CMAKE_VERSION VERSION_LESS 3.28)
        add_executable(main "${SCAN}/main.cpp")
    else()
        add_subdirectory("${SCAN}" scan)
    endif()
    target_link_libraries(main PRIVATE phone)
    set_target_properties(main PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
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
if(ANDROID AND api GREATER_EQUAL 30)
    expect(HAVE_MEMFD_CREATE TRUE)
else()
    expect(HAVE_MEMFD_CREATE ${linux})
endif()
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
cat > "$work/phone.cpp" <<'EOF'
#include <android/log.h>
#include <cmath>
#include <cstdlib>
#include <zlib.h>
extern "C" int phone(double value) {
    return __android_log_write(ANDROID_LOG_INFO, "phone", zlibVersion()) + std::abs(int(std::cos(value)));
}
EOF
for place in prefix root/packages system; do
    name=tonic_${place%/*}
    mkdir -p "$work/$place/lib/cmake/$name" "$work/$place/include"
    : > "$work/$place/lib/lib$name.a"
    : > "$work/$place/include/$name.h"
    : > "$work/$place/lib/cmake/$name/${name}Config.cmake"
done

check_android() {
    cmake -S "$work" -B "$work/$target" &&
        cmake --build "$work/$target" &&
        "$(command -v python3 || command -v python)" -B - "$root/tests/targets" "$work/$target" "$stl" <<'PY'
from pathlib import Path
import sys

sys.path.insert(0, sys.argv[1])
from elf_file import Elf

build = Path(sys.argv[2])
library = Elf((build / "libphone.so").read_bytes())
if library.soname != "libphone.so":
    raise SystemExit(f"wrong Android soname: {library.soname}")
if not {"liblog.so", "libz.so"} <= set(library.needed):
    raise SystemExit(f"wrong Android libraries: {library.needed}")
program = Elf((build / "main").read_bytes())
if ("libc++_shared.so" in program.needed) != (sys.argv[3] == "c++_shared"):
    raise SystemExit(f"wrong Android C++ runtime for {sys.argv[3]}: {program.needed}")
PY
}

failed=0
case " $targets " in
*" aarch64-linux-android "*)
    android_level() {
        cmake -G Ninja -S "$work" -B "$work/level" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" \
            -DCMAKE_FIND_ROOT_PATH="$work/root" -DCMAKE_PREFIX_PATH="$work/prefix;/packages" -DEXPECT_STL=c++_static \
            -DSCAN="$root/tests/build-systems/scan" "$@" > "$work/log" 2>&1
    }
    if android_level -DTONIC_TARGET=aarch64-linux-android -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-33 -DEXPECT_API=33 &&
        cmake --build "$work/level" >> "$work/log" 2>&1; then
        echo "ANDROID_PLATFORM chooses the level"
    else
        failed=1
        echo "ANDROID_PLATFORM does not choose the level" >&2
        cat "$work/log" >&2
    fi
    mkdir -p "$work/switches"
    cat > "$work/switches/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(switches C CXX)
add_library(switches SHARED switches.c switches.cpp)
target_compile_definitions(switches PRIVATE MAJOR=${ANDROID_NDK_MAJOR} MINOR=${ANDROID_NDK_MINOR} BUILD=${ANDROID_NDK_BUILD} BETA=${ANDROID_NDK_BETA})
if(NOT ANDROID_NDK_REVISION MATCHES "^${ANDROID_NDK_MAJOR}[.]${ANDROID_NDK_MINOR}[.]${ANDROID_NDK_BUILD}(-beta[0-9]+)?$" OR
   NOT ANDROID_NDK_RELEASE STREQUAL "r${ANDROID_NDK_REVISION}")
    message(FATAL_ERROR "wrong ANDROID_NDK_REVISION ${ANDROID_NDK_REVISION} or RELEASE ${ANDROID_NDK_RELEASE}")
endif()
set_target_properties(switches PROPERTIES LINKER_LANGUAGE CXX)
EOF
    cat > "$work/switches/switches.c" <<'EOF'
#include <android/ndk-version.h>
#include <string.h>
#if MAJOR < 30 || MAJOR != __NDK_MAJOR__ || MINOR != __NDK_MINOR__ || BUILD != __NDK_BUILD__ || BETA != __NDK_BETA__
#error CMake and the header name different versions of the NDK
#endif
#if !defined(__SSP_STRONG__) || _FORTIFY_SOURCE != 2
#error not hardened
#endif
#if defined(WEAK) != defined(__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__) || defined(PAGES) != defined(__BIONIC_DEPRECATED_PAGE_SIZE_MACRO) || (defined(LATEST) && __ANDROID_API__ != 37)
#error wrong switches
#endif
#ifndef NONE
_Static_assert(sizeof(OWN_TEXT) == 2 && OWN_TEXT[0] == 92, "a backslash of the user's flags is lost");
#endif
__attribute__((visibility("hidden"))) const char *unused(void) { return "text of an unused function"; }
void copy(const char *text) {
    char room[8];
    strcpy(room, text);
    __asm__ volatile("" : : "r"(room) : "memory");
}
EOF
    cat > "$work/switches/switches.cpp" <<'EOF'
#if defined(PLAIN) == defined(__cpp_exceptions) || defined(PLAIN) == defined(__cpp_rtti)
#error wrong features of C++
#endif
#if defined(NONE) == __has_include(<vector>)
#error wrong C++ library
#endif
#ifndef NONE
#include <string>
int length(const char *text) { return int(std::string(text).append("tonic tests a long word").size()); }
#endif
EOF
    switches() {
        flags=$1
        shift
        cmake -G Ninja -S "$work/switches" -B "$work/level" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" \
            -DTONIC_TARGET=aarch64-linux-android -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE="-O2 $flags" \
            -DCMAKE_CXX_FLAGS_RELEASE="-O2 $flags" "$@" > "$work/log" 2>&1 && cmake --build "$work/level" >> "$work/log" 2>&1
    }
    built() {
        for word in "$@"; do
            grep -q -a -e "$word" "$work/level/libswitches.so" || { echo "no $word" >> "$work/log"; return 1; }
        done
        for flag in -g -DANDROID -fdata-sections -ffunction-sections -funwind-tables -fstack-protector-strong -no-canonical-prefixes \
            -D_FORTIFY_SOURCE=2 -Wl,--build-id=sha1 -Wl,--fatal-warnings -Qunused-arguments -Wl,--no-undefined-version \
            -Wl,--no-undefined -Wl,--gc-sections $expected; do
            grep -q -e " $flag\( \|\$\)" "$work/level/build.ninja" || { echo "no $flag" >> "$work/log"; return 1; }
        done
        ! grep -q -a "text of an unused function" "$work/level/libswitches.so"
    }
    # The user's own flags stay beside them, and the second to fourth configure change the switches of the same folder.
    rm -rf "$work/level"
    if expected="-Wl,--no-rosegment -Werror=format-security -DOWN_C -DOWN_CXX -Wl,-z,nodelete" &&
        CFLAGS='-DOWN_C -DOWN_TEXT=\"\\\\\"' switches "" -DCMAKE_CXX_FLAGS=-DOWN_CXX -DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,nodelete -DANDROID_STL=c++_shared &&
        built __strcpy_chk __stack_chk_fail libc++_shared.so &&
        "$tonic" objcopy --dump-section=.note.gnu.build-id="$work/id" "$work/level/libswitches.so" "$work/copy.so" && [ -s "$work/id" ] &&
        switches "" -DANDROID_STL=c++_static && ! grep -q -a libc++_shared.so "$work/level/libswitches.so" &&
        expected="-Werror=unguarded-availability -Wno-error=format-security -Wl,-z,max-page-size=4096 -DOWN_C -DOWN_CXX" &&
        switches "-DWEAK -DPAGES -DLATEST -DPLAIN" -DANDROID_WEAK_API_DEFS=ON -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=OFF \
            -DANDROID_DISABLE_FORMAT_STRING_CHECKS=ON -DANDROID_PLATFORM=latest "-DANDROID_CPP_FEATURES=no-exceptions no-rtti" &&
        built __strcpy_chk && rm -rf "$work/level" && switches -DNONE -DANDROID_STL=none; then
        echo "Android's flags and switches are the NDK's"
    else
        failed=1
        echo "Android's flags or switches are not the NDK's" >&2
        cat "$work/log" >&2
    fi
    # What Gradle passes. It names no target, and packs every library outside the link's sysroot into the app.
    rm -rf "$work/level"
    mkdir -p "$work/level/.cmake/api/v1/query"
    : > "$work/level/.cmake/api/v1/query/codemodel-v2"
    if android_level -DCMAKE_SYSTEM_NAME=Android -DCMAKE_SYSTEM_VERSION=33 -DANDROID_PLATFORM=android-33 -DANDROID_ABI=arm64-v8a \
        -DCMAKE_ANDROID_ARCH_ABI=arm64-v8a -DANDROID_NDK="$work/ndk" -DCMAKE_ANDROID_NDK="$work/ndk" -DEXPECT_API=33 -DEXPECT_NDK=ON &&
        cmake --build "$work/level" >> "$work/log" 2>&1 &&
        "$(command -v python3 || command -v python)" -B - "$work/level/.cmake/api/v1/reply" >> "$work/log" 2>&1 <<'PY'
from pathlib import Path
import json
import sys

links = [target["link"] for target in (json.loads(path.read_text()) for path in Path(sys.argv[1]).glob("target-*.json")) if "link" in target]
names = set()
for link in links:
    for part in link["commandFragments"]:
        if part["role"] == "libraries" and part["fragment"].endswith("liblog.so"):
            names.add("liblog.so")
            # Gradle turns the slashes of both, as CMake on Windows mixes them.
            if not part["fragment"].replace("\\", "/").startswith(link["sysroot"]["path"].replace("\\", "/") + "/"):
                raise SystemExit(f"{part['fragment']} is not under {link['sysroot']['path']}")
if not names:
    raise SystemExit(f"no liblog.so in {links}")
PY
    then
        echo "Gradle's arguments choose the target and keep Android's libraries out of the app"
    else
        failed=1
        echo "Gradle's arguments do not work" >&2
        cat "$work/log" >&2
    fi
    rm -rf "$work/level"
    if android_level -DANDROID_ABI=armeabi-v7a || ! grep -q "tonic: ANDROID_ABI must be arm64-v8a or x86_64, not armeabi-v7a" "$work/log"; then
        failed=1
        echo "a 32-bit ANDROID_ABI is not refused" >&2
    fi
    for option in ANDROID_PLATFORM=android-33 ANDROID_NATIVE_API_LEVEL=33 ANDROID_ABI=x86_64; do
        rm -rf "$work/level"
        if android_level -DTONIC_TARGET=aarch64-linux-android.31 -D$option || ! grep -q "tonic: ${option%%=*} .*disagrees" "$work/log"; then
            failed=1
            echo "$option is not refused for level 31 of arm64" >&2
        fi
    done
    ;;
esac
for generator in Xcode "Visual Studio 17 2022"; do
    if cmake "-DCMAKE_GENERATOR=$generator" -P "$root/cmake/tonic.cmake" > "$work/log" 2>&1 ||
        ! grep -q "tonic: $generator projects" "$work/log"; then
        failed=1
        echo "the $generator generator is not refused" >&2
    fi
done
for target in $targets; do
    set --
    case $target in
    *-linux-android*)
        stl=c++_static
        case $target in
        *.31) stl=c++_shared; set -- -DANDROID_STL="$stl" ;;
        *.30) set -- -DANDROID_STL="$stl" ;;
        esac
        set -- "$@" -DEXPECT_STL="$stl" -DSCAN="$root/tests/build-systems/scan"
        ;;
    esac
    if cmake -G Ninja -S "$work" -B "$work/$target" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
        -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" -DCMAKE_FIND_ROOT_PATH="$work/root" \
        -DCMAKE_PREFIX_PATH="$work/prefix;/packages" "$@" > "$work/log" 2>&1 &&
        cmake --build "$work/$target" >> "$work/log" 2>&1 &&
        { [ "$(target_os "$target")" != android ] || check_android >> "$work/log" 2>&1; }; then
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

mkdir "$work/default"
cat > "$work/default/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(default C)
add_library(answer SHARED answer.c)
add_executable(default main.c)
target_link_libraries(default PRIVATE answer)
add_custom_target(run ALL COMMAND default DEPENDS default)
EOF
loader() {
    LC_ALL=C grep -ao '/lib[0-9]*/ld-[a-z0-9_.-]*' "$1" | head -n 1
}
cp "$work/answer.c" "$work/default/answer.c"
echo 'int answer(void);
int main(void) { return answer() != 42; }' > "$work/default/main.c"
if cmake -G Ninja -S "$work/default" -B "$work/default/build" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
    -DTONIC_EXECUTABLE="$tonic" > "$work/log" 2>&1 && cmake --build "$work/default/build" >> "$work/log" 2>&1 &&
    { [ "$host_os" != linux ] || {
        "$tonic" cc -shared "$work/answer.c" -o "$work/default/libanswer.so" &&
        "$tonic" cc "$work/default/main.c" "$work/default/libanswer.so" -o "$work/default/plain" &&
        [ "$(loader "$work/default/build/default")" = "$(loader "$work/default/plain")" ]
    }; }; then
    echo "a program for the default target is the one tonic cc makes and runs"
else
    failed=1
    cat "$work/log" >&2
    echo "a program for the default target is not the one tonic cc makes, or does not run"
fi

mkdir "$work/modules"
cat > "$work/modules/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.28)
project(modules CXX)
set(CMAKE_CXX_STANDARD 20)
add_library(modules STATIC use.cpp)
target_sources(modules PUBLIC FILE_SET CXX_MODULES FILES answer.cppm)
EOF
echo 'export module answer;
export int answer() { return 42; }' > "$work/modules/answer.cppm"
case $host_os in
windows) scanned=x86_64-linux-musl macro=__linux__ ;;
*) scanned=x86_64-windows-gnu macro=_WIN32 ;;
esac
echo "#ifdef $macro
import answer;
int use() { return answer(); }
#endif" > "$work/modules/use.cpp"
if ! printf '3.28\n%s\n' "$(cmake --version | sed -n 's/^cmake version //p')" | sort -c -V 2> /dev/null; then
    echo "modules not checked: they need CMake 3.28"
elif cmake -G Ninja -S "$work/modules" -B "$work/modules/build" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
    -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET=$scanned > "$work/log" 2>&1 &&
    cmake --build "$work/modules/build" >> "$work/log" 2>&1; then
    echo "modules are scanned for the target"
else
    failed=1
    cat "$work/log" >&2
    echo "modules are not scanned for the target"
fi

mkdir "$work/tools"
cat > "$work/tools/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(tools NONE)
foreach(tool AR RANLIB OBJCOPY DLLTOOL STRIP INSTALL_NAME_TOOL RC_COMPILER)
    if(NOT CMAKE_${tool} STREQUAL "${USER_DIRECTORY}/${tool}")
        message(SEND_ERROR "the user's CMAKE_${tool} became ${CMAKE_${tool}}")
    endif()
endforeach()
EOF
set --
for tool in AR RANLIB OBJCOPY DLLTOOL STRIP INSTALL_NAME_TOOL RC_COMPILER; do set -- "$@" -DCMAKE_$tool="$work/tools/$tool"; done
if cmake -G Ninja -S "$work/tools" -B "$work/tools/build" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
    -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET=x86_64-windows-gnu -DUSER_DIRECTORY="$work/tools" "$@" > "$work/log" 2>&1; then
    echo "the user's tools are kept"
else
    failed=1
    cat "$work/log" >&2
    echo "the user's tools are not kept"
fi

search=$work/search
plant() {
    mkdir -p "$search/$1/lib/cmake/$2" "$search/$1/include"
    : > "$search/$1/lib/lib$2.a"
    : > "$search/$1/include/$2.h"
    : > "$search/$1/lib/cmake/$2/$2Config.cmake"
}
for place in machine plain registry variable environment root root_environment direct hint; do plant $place tonic_$place; done
plant machine tonic_both
plant variable tonic_both
mkdir -p "$search/machine/bin" "$search/hint/bin" "$search/environment/bin" "$search/home/.cmake/packages/tonic_registry" "$search/fetched"
: > "$search/libtonic_project.a"
for tool in machine/bin/tonic_tool machine/bin/tonic_both_tool environment/bin/tonic_both_tool plain/tonic_plain_tool hint/bin/tonic_hint_tool; do
    if [ "$host_os" = windows ]; then tool=$tool.exe; fi
    echo '#!/bin/sh' > "$search/$tool"
    chmod +x "$search/$tool"
done
echo "$search/registry/lib/cmake/tonic_registry" > "$search/home/.cmake/packages/tonic_registry/package"
echo 'project(fetched NONE)' > "$search/fetched/CMakeLists.txt"
cat > "$search/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(search C)
include(FetchContent)
FetchContent_Declare(tonic_fetched SOURCE_DIR "${CMAKE_SOURCE_DIR}/fetched" OVERRIDE_FIND_PACKAGE)
file(WRITE "${CMAKE_BINARY_DIR}/built/lib/cmake/tonic_built/tonic_builtConfig.cmake" "")

function(expect name expected)
    if((expected AND NOT ${name}) OR (NOT expected AND ${name}))
        message(SEND_ERROR "${name} is '${${name}}', expected ${expected}")
    endif()
endfunction()

foreach(place machine plain registry variable environment root root_environment direct both fetched)
    find_package(tonic_${place} CONFIG QUIET)
endforeach()
find_package(tonic_hint CONFIG QUIET HINTS "${CMAKE_SOURCE_DIR}/hint")
find_package(tonic_built CONFIG QUIET PATHS "${CMAKE_BINARY_DIR}/built")
foreach(place machine plain registry)
    expect(tonic_${place}_FOUND FALSE)
endforeach()
foreach(place variable environment root root_environment direct hint built both fetched)
    expect(tonic_${place}_FOUND TRUE)
endforeach()
if(NOT tonic_both_DIR STREQUAL "${CMAKE_SOURCE_DIR}/variable/lib/cmake/tonic_both")
    message(SEND_ERROR "tonic_both is in ${tonic_both_DIR}, which the user did not name")
endif()
foreach(place machine plain variable environment)
    find_library(LIBRARY_${place} tonic_${place})
    find_path(INCLUDE_${place} tonic_${place}.h)
endforeach()
foreach(kind LIBRARY INCLUDE)
    expect(${kind}_machine FALSE)
    expect(${kind}_plain FALSE)
    expect(${kind}_variable TRUE)
    expect(${kind}_environment TRUE)
endforeach()
find_library(PROJECT_LIBRARY tonic_project PATHS "${CMAKE_SOURCE_DIR}")
expect(PROJECT_LIBRARY TRUE)
find_program(TOOL tonic_tool)
find_program(PLAIN_TOOL tonic_plain_tool)
find_program(HINT_TOOL tonic_hint_tool HINTS "${CMAKE_SOURCE_DIR}/hint/bin")
expect(TOOL TRUE)
expect(PLAIN_TOOL TRUE)
expect(HINT_TOOL TRUE)
find_program(BOTH_TOOL tonic_both_tool)
if(NOT BOTH_TOOL MATCHES "/environment/bin/")
    message(SEND_ERROR "tonic_both_tool is ${BOTH_TOOL}, which the user did not name")
endif()
set(tonic_machine_ROOT "${CMAKE_SOURCE_DIR}/machine")
find_package(tonic_machine CONFIG QUIET)
expect(tonic_machine_FOUND TRUE)
EOF
searches() {
    label=$1
    source=$2
    shift 2
    if HOME="$search/home" CMAKE_PREFIX_PATH="$search/environment" tonic_root_environment_ROOT="$search/root_environment" \
        PATH="$machine/machine/bin:$machine/plain:$PATH" cmake -G Ninja -S "$source" -B "$source/build-$label" \
        -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$native" "$@" > "$work/log" 2>&1; then
        echo "$native $label: only what the user named is found"
    else
        failed=1
        cat "$work/log" >&2
        echo "$native $label: the wrong packages are found"
    fi
}
machine=$search
if [ "$host_os" = windows ]; then machine=$(cygpath -au "$search"); fi
searches packages "$search" -DCMAKE_PREFIX_PATH="$search/variable" -Dtonic_root_ROOT="$search/root" \
    -Dtonic_direct_DIR="$search/direct/lib/cmake/tonic_direct"
mkdir "$work/named"
cat > "$work/named/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(named C)
find_package(tonic_machine CONFIG REQUIRED)
find_library(LIBRARY tonic_machine REQUIRED)
EOF
searches named-machine "$work/named" -DCMAKE_PREFIX_PATH="$search/machine"
searches switched-on "$work/named" -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=ON -DLIBRARY=unused

config=$work/pkg-config
mkdir -p "$config/plain"
cat > "$config/plain/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(plain NONE)
find_package(PkgConfig REQUIRED)
EOF
if ! command -v pkg-config > /dev/null 2>&1; then
    echo "pkg-config not checked: it is not installed"
elif ! cmake -G Ninja -S "$config/plain" -B "$config/plain/build" > "$work/log" 2>&1; then
    echo "pkg-config not checked: CMake cannot run $(command -v pkg-config) without tonic either"
else
    for place in variable environment named library; do
        mkdir -p "$config/$place/lib/pkgconfig" "$config/$place/include"
        printf 'prefix=%s\nName: %s\nDescription: %s\nVersion: 1\nLibs: -L${prefix}/lib -ltonic_%s\nCflags: -I${prefix}/include\n' \
            "$config/$place" "$place" "$place" "$place" > "$config/$place/lib/pkgconfig/tonic_$place.pc"
    done
    cat > "$config/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(config NONE)
find_package(PkgConfig REQUIRED)
foreach(name IN LISTS FOUND)
    pkg_check_modules(${name} REQUIRED ${name})
endforeach()
foreach(name IN LISTS HIDDEN)
    pkg_check_modules(hidden QUIET ${name})
    if(hidden_FOUND)
        message(SEND_ERROR "pkg-config finds ${name}, which the user did not name")
    endif()
endforeach()
EOF
    configures() {
        label=$1
        target=$2
        folder=$3
        shift 3
        if env ${folder:+"PKG_CONFIG_LIBDIR=$folder"} CMAKE_PREFIX_PATH="$config/environment" PKG_CONFIG_PATH="$config/named/lib/pkgconfig" \
            cmake -G Ninja -S "$config" -B "$config/$target-$label" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" \
            -DTONIC_TARGET="$target" -DCMAKE_PREFIX_PATH="$config/variable" "$@" > "$work/log" 2>&1; then
            echo "$target pkg-config $label: only what the user named is found"
        else
            failed=1
            cat "$work/log" >&2
            echo "$target pkg-config $label: the wrong packages are found"
        fi
    }
    machine=$(env -u PKG_CONFIG_PATH -u PKG_CONFIG_LIBDIR pkg-config --list-all 2> /dev/null | sed -e 's/ .*//' -e '/^pkg-config$/d' -e '/^pkgconf$/d' | sed -n 1p)
    echo "pkg-config of this machine lists ${machine:-no packages, so none can be hidden}"
    crossed=x86_64-linux-musl
    if [ "$native" = "$crossed" ]; then crossed=aarch64-linux-musl; fi
    for target in "$native" "$crossed"; do
        configures packages "$target" "" -DFOUND="tonic_variable;tonic_environment;tonic_named" -DHIDDEN="$machine"
        configures folder "$target" "$config/library/lib/pkgconfig" -DFOUND=tonic_library
    done
fi
if [ "$host_os" = windows ]; then
    mkdir -p "$work/moved"
    printf 'cmake_minimum_required(VERSION 3.24)\nproject(moved C RC)\nadd_library(answer STATIC answer.c)\nadd_executable(moved main.c resource.rc)\ntarget_link_libraries(moved answer)\n' > "$work/moved/CMakeLists.txt"
    echo 'int answer(void) { return 0; }' > "$work/moved/answer.c"
    echo 'int answer(void); int main(void) { return answer(); }' > "$work/moved/main.c"
    echo '1 RCDATA { "resource" }' > "$work/moved/resource.rc"
    count=0
    for folder in '100% a%PATH%b' 'my tools é 空 т'; do
        count=$((count + 1))
        mkdir -p "$work/$folder"
        cp "$tonic" "$(dirname "$tonic")/ld.lld.exe" "$work/$folder/"
        cp -R "$(dirname "$tonic")/lib" "$work/$folder/lib"
        if cmake -G Ninja -S "$work/moved" -B "$work/moved/$count" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
            -DTONIC_EXECUTABLE="$work/$folder/$(basename "$tonic")" -DTONIC_TARGET="$native" > "$work/log" 2>&1 &&
            cmake --build "$work/moved/$count" >> "$work/log" 2>&1 && "$work/moved/$count/moved.exe"; then
            echo "$native: tonic in '$folder' builds a library and a resource"
        else
            failed=1
            cat "$work/log" >&2
            echo "$native: tonic in '$folder' does not build a library and a resource"
        fi
    done
fi

if [ "$host_os" = macos ]; then
    mkdir -p "$work/sdk"
    for place in variable environment root; do
        mkdir -p "$work/$place/lib" "$work/$place/include"
        : > "$work/$place/lib/libz.a"
        echo '#define ZLIB_VERSION "1.0"' > "$work/$place/include/zlib.h"
    done
    cat > "$work/sdk/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(sdk C)
find_package(ZLIB)
find_library(CORE_FOUNDATION CoreFoundation)
find_path(CORE_FOUNDATION_HEADER CoreFoundation/CoreFoundation.h)
if(CORE_FOUNDATION)
    include(CheckCSourceCompiles)
    set(CMAKE_REQUIRED_LIBRARIES "${CORE_FOUNDATION}")
    check_c_source_compiles("#include <CoreFoundation/CoreFoundation.h>
        int main(void) { return CFStringGetLength(CFSTR(\"abc\")) != 3; }" LINKS_CORE_FOUNDATION)
    if(NOT LINKS_CORE_FOUNDATION)
        message(SEND_ERROR "cannot use ${CORE_FOUNDATION} with this compiler")
    endif()
endif()
find_package(tonic_machine CONFIG QUIET)
find_library(MACHINE tonic_machine)
if(tonic_machine_FOUND OR MACHINE)
    message(SEND_ERROR "found this machine's ${tonic_machine_DIR} ${MACHINE}")
endif()
if(CMAKE_OSX_SYSROOT AND NOT SDK)
    message(SEND_ERROR "compiles with ${CMAKE_OSX_SYSROOT}, but no SDK was named")
endif()
foreach(name ZLIB_LIBRARY ZLIB_INCLUDE_DIR CORE_FOUNDATION CORE_FOUNDATION_HEADER)
    set(place "${SDK}")
    if(name MATCHES ZLIB)
        set(place "${ZLIB}")
    endif()
    string(FIND "${${name}}" "${place}/" position)
    if(place AND NOT position EQUAL 0)
        message(SEND_ERROR "${name} is ${${name}}, which is not in ${place}")
    elseif(NOT place AND ${name})
        message(SEND_ERROR "${name} is ${${name}}, but no SDK was named")
    endif()
endforeach()
EOF
    finds_sdk() {
        label=$1
        target=$2
        prefix=$3
        shift 3
        if PATH="$search/machine/bin:$PATH" CMAKE_PREFIX_PATH="$prefix" cmake -G Ninja -S "$work/sdk" -B "$work/sdk/$target-$label" \
            -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" "$@" > "$work/log" 2>&1; then
            echo "$target SDK $label: the right libraries are found"
        else
            failed=1
            cat "$work/log" >&2
            echo "$target SDK $label: the wrong libraries are found"
        fi
    }
    sdk=$(host_sdk "$native")
    named=$(xcrun -sdk macosx --show-sdk-path)
    for target in aarch64-macos x86_64-macos; do
        finds_sdk none "$target" ""
        SDKROOT=$sdk finds_sdk SDKROOT "$target" ""
        finds_sdk path "$target" "" -DCMAKE_OSX_SYSROOT="$sdk" -DSDK="$sdk" -DZLIB="$sdk"
        finds_sdk name "$target" "" -DCMAKE_OSX_SYSROOT=macosx -DSDK="$named" -DZLIB="$named"
    done
    mkdir -p "$work/agree"
    make_sdk "$work/agree/named" "$work/agree/main.c"
    printf 'cmake_minimum_required(VERSION 3.24)\nproject(agree C)\nadd_executable(main main.c)\ntarget_link_libraries(main "-framework Sample" extra)\n' > "$work/agree/CMakeLists.txt"
    for target in aarch64-macos x86_64-macos; do
        if "$tonic" cc -target "$target" -isysroot "$work/agree/named" "$work/agree/main.c" -framework Sample -lextra -o "$work/agree/$target" > "$work/log" 2>&1 &&
            cmake -G Ninja -S "$work/agree" -B "$work/agree/build-$target" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/tonic.cmake" \
                -DTONIC_EXECUTABLE="$tonic" -DTONIC_TARGET="$target" -DCMAKE_OSX_SYSROOT="$work/agree/named" >> "$work/log" 2>&1 &&
            cmake --build "$work/agree/build-$target" >> "$work/log" 2>&1; then
            echo "$target SDK agree: CMake and the command line use the named SDK"
        else
            failed=1
            cat "$work/log" >&2
            echo "$target SDK agree: CMake and the command line differ"
        fi
    done
    finds_sdk variable "$native" "$work/environment" -DCMAKE_OSX_SYSROOT="$sdk" -DSDK="$sdk" -DCMAKE_PREFIX_PATH="$work/variable" -DZLIB="$work/variable"
    finds_sdk environment "$native" "$work/environment" -DCMAKE_OSX_SYSROOT="$sdk" -DSDK="$sdk" -DZLIB="$work/environment"
    finds_sdk root "$native" "$work/environment" -DCMAKE_OSX_SYSROOT="$sdk" -DSDK="$sdk" -DZLIB_ROOT="$work/root" -DZLIB="$work/root"
fi
exit $failed
