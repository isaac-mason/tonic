#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
. "$root/tests/host.sh"

failures=0
fail() {
    echo "driver-options: $*" >&2
    failures=$((failures + 1))
}
runs() {
    label=$1
    shift
    "$tonic" "$@" > out 2> log || fail "$label: $(head -n 3 log)"
}
echo 'int main(void) { return 0; }' > main.c
runs 'host target' cc main.c -o host
runs 'host target help' cc --help
grep -q 'USAGE' out || fail 'cc --help prints no help'
runs 'running for the host' cc main.c -o host.exe
if [ -f host.exe ]; then
    ./host.exe || fail 'the host program does not run'
fi

echo 'int class;' > named_class.c
cp named_class.c named_class.h
cp named_class.c named_class.m
echo 'class Named {};' > named_class.cpp
for pair in c:c h:c-header; do
    source=named_class.${pair%:*}
    language=${pair#*:}
    runs "cc -fsyntax-only $source" cc -fsyntax-only "$source"
    runs "c++ -x $language" c++ -x "$language" -fsyntax-only "$source"
    if "$tonic" c++ -fsyntax-only "$source" 2> log; then fail "c++ compiles $source as $language"; fi
    grep -q "tonic: warning: treating '$language' input as 'c++${language#c}' when in C++ mode, this behavior is deprecated \[-Wdeprecated\]" log ||
        fail "c++ $source: $(head -n 1 log)"
done
runs 'c++ and an Objective-C source' c++ -c named_class.m -o named_class.o
runs 'cc and a C++ source' cc -c named_class.cpp -o named_class.o

mkdir include
echo '#define PROJECT_HEADER 1' > include/elf.h
echo '#define PROJECT_HEADER 1' > include/stdio.h
echo '#include <elf.h>
#include <stdio.h>
#if !PROJECT_HEADER
#error system header
#endif' > order.c
echo '#include <string>
std::string text("x");' > object.mm
cp object.mm object.txt
echo '#include <stdlib.h>
#include <stdint.h>
#ifdef __cplusplus
#error C compiled as C++
#endif
int main(void) { return EXIT_SUCCESS; }' > plain.c
echo 'int other() { return 0; }' > other.cpp
echo '#define FROM_HEADER 1
static inline int header_value(void) { return 0; }' > pre.h
echo '#if !FROM_HEADER
#error no precompiled header
#endif
int main(void) { return header_value(); }' > use_pre.c
for target in x86_64-linux-musl aarch64-linux-gnu aarch64-macos x86_64-windows-gnu; do
    runs "$target -isystem" cc -target "$target" -isystem include -c order.c -o order.o
    runs "$target .mm" cc -target "$target" -c object.mm -o object.o
    runs "$target -x objective-c++" cc -target "$target" -x objective-c++ -c object.txt -o object.o
    runs "$target mixed C and C++" cc -target "$target" plain.c other.cpp -o mixed.exe
    for first in '' -c; do
        # shellcheck disable=SC2086
        runs "$target header $first" cc -target "$target" $first -x c-header pre.h -o pre.pch
        runs "$target header $first used with -c" cc -target "$target" -include-pch pre.pch -c use_pre.c -o use_pre.o
        runs "$target header $first used in one step" cc -target "$target" -include-pch pre.pch use_pre.c -o use_pre.exe
    done
done
echo '#include <string>
int main(int count, char **) { return std::string(count, 0).size() == 0; }' > uses_string.cpp
runs 'an object that uses std::string' cc -target x86_64-linux-musl -c uses_string.cpp -o uses_string.o
runs 'cc --driver-mode=g++ and an object' cc -target x86_64-linux-musl --driver-mode=g++ uses_string.o -o uses_string
if "$tonic" c++ -target x86_64-linux-musl --driver-mode=gcc uses_string.o -o uses_string > out 2> log; then
    fail 'c++ --driver-mode=gcc links the C++ library'
fi
executable=
case $tonic in *.exe) executable=.exe ;; esac
for linker in $(tr -d '\r' < "$root/cmake/linker-names.txt"); do
    "$(dirname "$tonic")/$linker$executable" --version > out 2> log || fail "$linker --version: $(head -n 3 log)"
    grep -q LLD out || fail "$linker --version prints $(head -n 1 out)"
done
echo '#include <windows.h>
#if _WIN32_WINNT != 0x0601
#error wrong version
#endif' > version.c
runs '_WIN32_WINNT' cc -target x86_64-windows-gnu -Werror -D_WIN32_WINNT=0x0601 -c version.c -o version.o
runs '_WIN32_WINNT, separate' cc -target x86_64-windows-gnu -Werror -D _WIN32_WINNT=0x0601 -c version.c -o version.o

refuses() {
    label=$1
    expected=$2
    shift 2
    if "$tonic" "$@" > out 2> log; then
        fail "$label: accepted"
    elif ! grep -q -- "$expected" log; then
        fail "$label: $(head -n 3 log)"
    fi
}
refuses 'an empty -target' "target '' is not <arch>-<os>" cc -target '' -c main.c -o refused
refuses 'an empty --target=' "target '' is not <arch>-<os>" cc --target= -c main.c -o refused
echo '#include <stdio.h>' > libc.cpp
echo '#include <cpuid.h>' > builtin.cpp
echo '#include <string>' > cxx.cpp
for target in x86_64-linux-musl x86_64-linux-gnu x86_64-macos x86_64-windows-gnu; do
    for option in -O0 -nostdinc++; do
        runs "$target $option stdio.h" cc -target "$target" "$option" -c libc.cpp -o header.o
        runs "$target $option cpuid.h" cc -target "$target" "$option" -c builtin.cpp -o header.o
    done
    runs "$target string" cc -target "$target" -c cxx.cpp -o header.o
    for option in -nostdinc++ -nostdlibinc -nostdinc; do
        refuses "$target $option string" "'string' file not found" cc -target "$target" "$option" -c cxx.cpp -o header.o
    done
    for option in -nostdlibinc -nostdinc; do
        refuses "$target $option stdio.h" "'stdio.h' file not found" cc -target "$target" "$option" -c libc.cpp -o header.o
    done
    runs "$target -nostdlibinc cpuid.h" cc -target "$target" -nostdlibinc -c builtin.cpp -o header.o
    refuses "$target -nostdinc cpuid.h" "'cpuid.h' file not found" cc -target "$target" -nostdinc -c builtin.cpp -o header.o
    refuses "$target -nobuiltininc cpuid.h" "'cpuid.h' file not found" cc -target "$target" -nobuiltininc -c builtin.cpp -o header.o
done

system_folders() {
    label=$1
    shift
    runs "$label" cc "$@" -c libc.cpp -o header.o -###
    tr -d '\r' < log | grep -o '"-internal-[a-z-]*isystem" "[^"]*"'
}
expected=$(system_folders '-O0' -target x86_64-macos)
for options in '-nobuiltininc -ibuiltininc' '-ibuiltininc'; do
    # shellcheck disable=SC2086
    [ "$(system_folders "$options" -target x86_64-macos $options)" = "$expected" ] || fail "x86_64-macos $options changes the header folders"
done
[ "$(system_folders '-ibuiltininc -nobuiltininc' -target x86_64-macos -ibuiltininc -nobuiltininc)" = "$(system_folders '-nobuiltininc' -target x86_64-macos -nobuiltininc)" ] ||
    fail 'x86_64-macos -ibuiltininc -nobuiltininc differs from -nobuiltininc'
runs 'x86_64-macos -nostdinc -ibuiltininc cpuid.h' cc -target x86_64-macos -nostdinc -ibuiltininc -c builtin.cpp -o header.o
refuses 'x86_64-macos -nostdinc -ibuiltininc stdio.h' "'stdio.h' file not found" cc -target x86_64-macos -nostdinc -ibuiltininc -c libc.cpp -o header.o
refuses 'x86_64-linux-musl -nobuiltininc -ibuiltininc cpuid.h' "'cpuid.h' file not found" cc -target x86_64-linux-musl -nobuiltininc -ibuiltininc -c builtin.cpp -o header.o

for case in x86_64-linux-gnu:ld.lld aarch64-linux-musl:ld.lld aarch64-macos:ld64.lld x86_64-windows-gnu:ld.lld wasm32-freestanding:wasm-ld; do
    runs "${case%:*} -print-prog-name=ld" cc -target "${case%:*}" -print-prog-name=ld
    linker=$(tr -d '\r' < out)
    case $linker in
    */"${case#*:}" | *[/\\]"${case#*:}".exe) "$linker" --version 2>&1 | grep -q LLD || fail "$linker does not run" ;;
    *) fail "${case%:*} names the linker $linker" ;;
    esac
done
runs '-print-prog-name=nm' cc -target x86_64-linux-gnu -print-prog-name=nm
[ "$(tr -d '\r' < out)" = nm ] || fail "-print-prog-name=nm names $(cat out)"

cp main.c main.cpp
for target in x86_64-linux-musl aarch64-linux-gnu; do
    for pair in address:asan thread:tsan vptr:ubsan_standalone; do
        sanitizer=${pair%:*}
        runtime=libclang_rt.${pair#*:}
        for compiler in cc c++; do
            source=main.c
            if [ "$compiler" = c++ ]; then source=main.cpp; fi
            runs "$target $compiler -fsanitize=$sanitizer" "$compiler" -target "$target" "-fsanitize=$sanitizer" -### "$source" -o main
            grep -Fq "$runtime.a\"" log || fail "$target $compiler -fsanitize=$sanitizer leaves out $runtime.a"
            named=cc
            if grep -Fq "${runtime}_cxx.a\"" log; then named=c++; fi
            [ "$named" = "$compiler" ] || fail "$target $compiler -fsanitize=$sanitizer: wrong use of ${runtime}_cxx.a"
        done
        for compiler in cc c++; do
            label="$target $compiler main.cpp -nostdlib++ -fsanitize=$sanitizer"
            runs "$label" "$compiler" -target "$target" -nostdlib++ "-fsanitize=$sanitizer" -### main.cpp -o main
            grep -Fq "${runtime}_cxx.a\"" log || fail "$label leaves out ${runtime}_cxx.a"
        done
    done
done

target=aarch64-macos
thunk='"-force_load" "libclang_rt.asan_dynamic_runtime_thunk_osx.a"'
while read -r use compiler options; do
    # shellcheck disable=SC2086
    runs "$target $compiler $options" "$compiler" -target "$target" $options -### main.c -o main
    if [ "$use" = with ]; then
        grep -Fq "$thunk" log || fail "$target $compiler $options leaves out the operators of AddressSanitizer"
    else
        ! grep -Fq "$thunk" log || fail "$target $compiler $options links the operators of AddressSanitizer"
    fi
done << 'EOF'
with c++ -fsanitize=address
with c++ -fsanitize=address -nostdlib++
with c++ -fsanitize=address -shared
with cc -fsanitize=address -lc++
with cc -fsanitize=address,fuzzer
without cc -fsanitize=address
without c++ -fsanitize=address -nodefaultlibs
without c++ -fsanitize=thread
without c++ -fsanitize=undefined
EOF

mkdir signed
output=signed/program
case $(uname -s) in
MINGW* | MSYS* | CYGWIN*) output='signed\program' ;;
esac
for target in x86_64-macos aarch64-macos; do
    runs "$target signature" cc -target "$target" main.c -o "$output"
    if LC_ALL=C grep -aq 'signed.program' signed/program; then fail "$target: the signature names the folder of the program"; fi
done

echo 'int value;' > empty.c
triple_of() {
    "$tonic" cc "$@" -S -emit-llvm empty.c -o triple.ll 2> log || { head -n 1 log; return; }
    sed -n 's/^target triple = "\(.*\)"/\1/p' triple.ll | tr -d '\r'
}
while read -r given canonical; do
    expected=$(triple_of -target "$canonical")
    for spelling in "-target $given" "--target=$given"; do
        # shellcheck disable=SC2086
        actual=$(triple_of $spelling)
        [ "$actual" = "$expected" ] || fail "$spelling gives $actual, expected $expected"
    done
done <<'EOS'
x86_64-unknown-linux-gnu x86_64-linux-gnu
x86_64-pc-linux-gnu x86_64-linux-gnu
aarch64-unknown-linux-musl aarch64-linux-musl
aarch64-apple-darwin aarch64-macos
arm64-apple-macosx13.0.0 aarch64-macos.13.0
aarch64-apple-macos13 aarch64-macos.13.0
aarch64-macos.13 aarch64-macos.13.0
arm64-macos.13.0 aarch64-macos.13.0
arm64-linux-musl aarch64-linux-musl
amd64-windows-gnu x86_64-windows-gnu
aarch64-macos.13 aarch64-macos.13.0
x86_64-apple-darwin23 x86_64-macos.14.0
x86_64-w64-mingw32 x86_64-windows-gnu
x86_64-pc-windows-gnu x86_64-windows-gnu
aarch64-w64-windows-gnu aarch64-windows-gnu
wasm32-unknown-unknown wasm32-freestanding
EOS
expected=$(triple_of -target aarch64-macos.12.0)
actual=$(triple_of -target arm64-apple-darwin23 -mmacosx-version-min=12.0)
[ "$actual" = "$expected" ] || fail "arm64-apple-darwin23 -mmacosx-version-min=12.0 gives $actual"
actual=$(MACOSX_DEPLOYMENT_TARGET=12.0 && export MACOSX_DEPLOYMENT_TARGET && triple_of -target arm64-apple-darwin23)
[ "$actual" = "$expected" ] || fail "arm64-apple-darwin23 with MACOSX_DEPLOYMENT_TARGET=12.0 gives $actual"
runs 'x86_64-unknown-linux-gnu.2.28' cc -target x86_64-unknown-linux-gnu.2.28 -c empty.c -o empty.o
refuses 'x86_64-linux-gnu.4294967298.31' "'4294967298.31' is not a glibc version" cc -target x86_64-linux-gnu.4294967298.31 -c empty.c -o empty.o
refuses 'x86_64-unknown-linux-gnu.9.99' 'glibc 9.99' cc -target x86_64-unknown-linux-gnu.9.99 -c empty.c -o empty.o
while read -r name expected; do
    echo _WIN32_WINNT > winnt.c
    runs "-target $name" cc -target "$name" -E -P winnt.c
    [ "$(tr -d '\r\n' < out)" = "$expected" ] || fail "-target $name gives _WIN32_WINNT $(tail -n 1 out)"
done <<'EOS'
x86_64-windows-gnu 0x0a00
x86_64-windows.win7-gnu 0x0601
aarch64-windows.win8_1...win11_kr 0x0603
x86_64-windows.0x06000000-gnu 0x0600
x86_64-windows.win10_rs5-gnu 0x0a00
x86_64-w64-windows10.0-gnu 0x0a00
EOS
for version in win9 7 10.0 Win7 win7... win7...win9; do
    refuses "-target x86_64-windows.$version-gnu" "'$version' is not a windows version range" cc -target "x86_64-windows.$version-gnu" -c empty.c -o empty.o
done
for name in aarch64-macos.0 aarch64-macos.0.0; do
    refuses "-target $name" 'is not a macos version range' cc -target "$name" -c empty.c -o empty.o
done
for name in x86_64-pc-windows-msvc aarch64-android arm64-apple-ios17.0 arm64-apple-ios17.0-macabi arm64e-apple-darwin \
    x86_64h-apple-darwin i686-w64-mingw32 x86_64-unknown-dragonfly wasm32-wasi \
    wasm32-freestandin wasm64-linx wasm32-foo-bar; do
    refuses "-target $name" "'$name'" cc -target "$name" -c empty.c -o empty.o
done

android_refuses() {
    refuses "$@"
    [ "$(wc -l < log)" -eq 1 ] || fail "$1: expected a one-line refusal"
}

for arch in aarch64 x86_64; do
    target=$arch-linux-android
    for name in "$target" "$target.29" "${target}29" "$arch-unknown-linux-android29"; do
        runs "-target $name" cc -target "$name" -c empty.c -o empty.o
        runs "-target $name triple" cc -target "$name" -print-target-triple
        grep -q "^$arch-unknown-linux-android29" out || fail "$name: $(cat out)"
    done
    for name in "$target.28" "$target.38" "$target.29.0" "$target." "$arch-unknown-linux-android28"; do
        android_refuses "$name" 'Android API level' cc -target "$name" -c empty.c -o empty.o
    done
    for mode in -c -r -shared; do
        for flag in -static -static-pie -no-pie -nopie -Wl,--no-pie -fsanitize=address -fsanitize=thread -fsanitize=undefined \
            -fsanitize=fuzzer -fsanitize=fuzzer-no-link -fsanitize-coverage=trace-pc-guard -fprofile-generate -fprofile-instr-generate \
            -fprofile-generate=out -fprofile-instr-generate=out -fcs-profile-generate=out -fprofile-arcs -fcoverage-mapping \
            -fmemory-profile -fxray-instrument --coverage -pg; do
            android_refuses "$target $mode $flag" 'not supported' cc -target "$target" "$mode" "$flag" main.c -o refused
        done
    done
    printf 'main:1:1\n 1: 1\n' > sample.prof
    for flag in -fcoverage-prefix-map=old=new -fcoverage-compilation-dir=. -fprofile-sample-use=sample.prof \
        -fno-sanitize=all -fno-profile-generate; do
        runs "$target $flag" cc -target "$target" "$flag" -O2 -c main.c -o main.o
    done
    # Clang reads indexed profiles even under -### when it compiles a source.
    for flag in -fprofile-use=missing.profdata -fprofile-instr-use=missing.profdata; do
        runs "$target $flag link" cc -target "$target" "$flag" -### main.o -o main
        refuses "$target $flag input" 'Error in reading profile missing.profdata' cc -target "$target" "$flag" -c main.c -o main.o
    done
    runs "$target disabled instrumentation" cc -target "$target" -fsanitize=address -fno-sanitize=all \
        -fprofile-instr-generate -fno-profile-instr-generate -c main.c -o main.o
    runs "$target trap-only checks" cc -target "$target" -fsanitize=undefined -fsanitize-trap=all -c main.c -o main.o
    android_refuses "$target nontrapping check" 'not supported' cc -target "$target" -fsanitize=undefined \
        -fsanitize-trap=all -fno-sanitize-trap=alignment -c main.c -o main.o
    runs "$target C++" c++ -target "$target" -### named_class.cpp -o main
    runs "$target shared C++" c++ -target "$target" -shared-libstdc++ -### named_class.cpp -o main
done
for name in arm-linux-androideabi armv7a-linux-androideabi29 i686-linux-android riscv64-linux-android; do
    android_refuses "$name" 'not yet supported' cc -target "$name" -c empty.c -o empty.o
done

ios_refuses() {
    refuses "$@"
    [ "$(wc -l < log)" -eq 1 ] || fail "$1: expected a one-line refusal"
}

unset IPHONEOS_DEPLOYMENT_TARGET
for target in aarch64-ios aarch64-ios-simulator; do
    suffix=${target#aarch64-ios}
    other=-simulator
    if [ "$suffix" ]; then other=; fi
    for name in "$target" "$target.17.4" "arm64-apple-ios17.4$suffix"; do
        actual=$(triple_of -target "$name" -arch arm64)
        [ "$actual" = "arm64-apple-ios17.4.0$suffix" ] || fail "$name gives $actual"
    done
    for option in "-mios$suffix-version-min=18.1" "-mtargetos=ios18.1$suffix"; do
        actual=$(triple_of -target "$target" "$option")
        [ "$actual" = "arm64-apple-ios18.1.0$suffix" ] || fail "$target $option gives $actual"
        runs "$target.18.1 $option" cc -target "$target.18.1" "$option" -c main.c -o main.o
        ios_refuses "$target.17.4 $option" 'disagrees' cc -target "$target.17.4" "$option" -c main.c -o refused
    done
    actual=$(IPHONEOS_DEPLOYMENT_TARGET=18.1 && export IPHONEOS_DEPLOYMENT_TARGET && triple_of -target "$target")
    [ "$actual" = "arm64-apple-ios18.1.0$suffix" ] || fail "$target with IPHONEOS_DEPLOYMENT_TARGET gives $actual"
    export IPHONEOS_DEPLOYMENT_TARGET=18.1
    ios_refuses "$target environment" 'disagrees' cc -target "$target.17.4" -c main.c -o refused
    unset IPHONEOS_DEPLOYMENT_TARGET
    ios_refuses "$target.17.3" '__ulock' cc -target "$target.17.3" -c main.c -o refused
    ios_refuses "$target -arch x86_64" 'arm64' cc -target "$target" -arch x86_64 -c main.c -o refused
    for option in "-mios$other-version-min=17.4" "-mtargetos=ios17.4$other" -mmacosx-version-min=17.4 -mtargetos=ios17.4-macabi; do
        ios_refuses "$target $option" 'disagrees' cc -target "$target" "$option" -c main.c -o refused
    done
    runs "$target coverage paths" cc -target "$target" -fcoverage-prefix-map=a=b -c main.c -o main.o
    ios_refuses "$target missing profile" 'Error in reading profile missing.profdata' cc -target "$target" -fprofile-use=missing.profdata -c main.c -o main.o
    runs "$target no sanitizer" cc -target "$target" -fsanitize=address -fno-sanitize=address -c main.c -o main.o
    runs "$target trap only" cc -target "$target" -fsanitize=undefined -fsanitize-trap=all -c main.c -o main.o
    for mode in -c -r -shared; do
        for flag in -fsanitize=address -fsanitize=thread -fsanitize=undefined -fsanitize=fuzzer -fsanitize=fuzzer-no-link \
            -fprofile-generate -fprofile-instr-generate -fcoverage-mapping --coverage -pg; do
            expected='not supported'
            if [ "$target/$flag" = aarch64-ios/-fsanitize=thread ]; then expected="unsupported option '-fsanitize=thread'"; fi
            ios_refuses "$target $mode $flag" "$expected" cc -target "$target" "$mode" "$flag" main.c -o refused
        done
    done
done
runs 'matching iPhone minimum' cc -target aarch64-ios -miphoneos-version-min=17.4 -c main.c -o main.o
ios_refuses 'Intel simulator' 'not yet supported' cc -target x86_64-apple-ios17.4-simulator -c main.c -o refused
for name in arm64-apple-ios17.4-macabi arm64-apple-tvos17.4 arm64-apple-watchos10 arm64-apple-xros1; do
    ios_refuses "$name" "'$name'" cc -target "$name" -c main.c -o refused
done

for name in armv7-unknown-linux-gnueabihf x86_64-unknown-linux-gnux32 x86_64-unknown-freebsd; do
    runs "-target $name" cc -target "$name" -c empty.c -o empty.o
done

echo 'int helper(void) { return 7; }' > helper.c
unsupported='does not support -pg option'
for architectures in '-target x86_64-macos' '-target aarch64-macos -arch x86_64' '-target aarch64-macos -arch arm64 -arch x86_64' \
    '-target aarch64-macos -arch x86_64 -arch arm64'; do
    # shellcheck disable=SC2086
    refuses "$architectures -pg" "$unsupported" cc $architectures -pg main.c -o main
    # shellcheck disable=SC2086
    runs "$architectures -pg -nostartfiles" cc $architectures -pg -nostartfiles -### main.c -o main
done
refuses 'x86_64-macos -pg -r' "$unsupported" cc -target x86_64-macos -pg -r main.c -o main.o
runs 'aarch64-macos -pg' cc -target aarch64-macos -pg main.c -o main
runs 'x86_64-macos -arch arm64 -pg' cc -target x86_64-macos -arch arm64 -pg main.c -o main
for option in -bundle -dynamiclib; do
    runs "x86_64-macos -pg $option" cc -target x86_64-macos -pg "$option" helper.c -o helper
done
for target in x86_64-linux-musl aarch64-linux-gnu; do
    runs "$target -pg -r" cc -target "$target" -pg -r main.c -o main.o
done

for target in aarch64-macos x86_64-macos; do
    for option in -flat_namespace -Wl,-flat_namespace '-Xlinker -flat_namespace' '-Wl,-undefined,suppress,-flat_namespace'; do
        # shellcheck disable=SC2086
        refuses "$target $option" "-flat_namespace is not supported for $target" cc -target "$target" -dynamiclib $option helper.c -o helper
    done
    runs "$target -Wl,-twolevel_namespace" cc -target "$target" -dynamiclib -Wl,-twolevel_namespace helper.c -o helper
    runs "$target -flat_namespace -c" cc -target "$target" -flat_namespace -Wl,-flat_namespace -c helper.c -o helper.o
done

runs 'unused library' cc -target x86_64-linux-gnu -c helper.c -lm -o helper.o
grep -q "warning: -lm: 'linker' input unused" log || fail "an unused library prints $(cat log)"
for option in -Llib -fuse-ld=lld -Wl,-z,now -rtlib=compiler-rt -unwindlib=libunwind -static-libgcc; do
    refuses "unused $option" unused cc -target x86_64-linux-gnu -Werror -c helper.c "$option" -o helper.o
done
option=$(cat "$root/tests/shared-cxx/option.txt")
for arguments in '-c helper.c' 'helper.c' '-r helper.c'; do
    # shellcheck disable=SC2086
    refuses "unused $option $arguments" "argument unused during compilation: '$option'" cc -target aarch64-linux-musl -Werror $arguments "$option" -o helper.o
done
refuses "unused $option -nostdlib++" "argument unused during compilation: '$option'" c++ -target aarch64-linux-musl -Werror -nostdlib++ "$option" -x c helper.c -o helper.o
runs "unused $option allowed" cc -target aarch64-linux-musl -Werror -Qunused-arguments -c helper.c "$option" -o helper.o
runs "unused $option in a region" cc -target aarch64-linux-musl -Werror --start-no-unused-arguments "$option" --end-no-unused-arguments -c helper.c -o helper.o
runs 'unused options allowed' cc -target x86_64-linux-gnu -Werror -Qunused-arguments -c helper.c -Llib -lm -o helper.o
for target in x86_64-linux-gnu aarch64-linux-musl aarch64-macos x86_64-windows-gnu; do
    options='-rtlib=compiler-rt -pthread -nostdinc++ -nobuiltininc'
    case $target in
    *-linux-*) options="$options -unwindlib=libunwind -static-libgcc -shared-libgcc -nolibc -rdynamic" ;;
    *-windows-*) options="$options -unwindlib=libunwind -static-libgcc -nolibc -mthreads" ;;
    esac
    # shellcheck disable=SC2086
    runs "$target options tonic handles" cc -target "$target" -Werror $options helper.c -o helper '-###'
    runs "$target C++ options tonic handles" c++ -target "$target" -Werror -stdlib=libc++ -c other.cpp -o other.o
done
runs 'unused options in a region' cc -target aarch64-linux-musl -Werror --start-no-unused-arguments -pthread -current_version 1 --end-no-unused-arguments helper.c -o helper '-###'
echo '.globl word
word:' > plain.s
runs 'assembly' cc -target aarch64-linux-gnu -Werror -c plain.s -o plain.o

links_pie() {
    label=$1
    expected=$2
    shift 2
    runs "$label" cc "$@" main.c -o main '-###'
    actual=no
    if grep '"ld.lld"' log | grep -q ' "-pie"'; then actual=yes; fi
    [ "$actual" = "$expected" ] || fail "$label: position independent executable: $actual, expected $expected"
}
for target in x86_64-linux-gnu aarch64-linux-gnu x86_64-linux-musl aarch64-linux-musl; do
    links_pie "$target ThreadSanitizer" yes -target "$target" -fsanitize=thread
    links_pie "$target ThreadSanitizer, turned off" no -target "$target" -fsanitize=thread -fno-sanitize=all
    links_pie "$target ThreadSanitizer -shared" no -target "$target" -fsanitize=thread -shared
    links_pie "$target AddressSanitizer" no -target "$target" -fsanitize=address
done

for option in -static -mkernel -fapple-kext; do
    runs "aarch64-macos $option -static-libsan" cc -target aarch64-macos "$option" -static-libsan -fsanitize=undefined main.c -o main
    for sanitizer in address undefined; do
        runs "aarch64-macos $option -static-libsan -fsanitize=$sanitizer" cc -target aarch64-macos "$option" -static-libsan "-fsanitize=$sanitizer" -### main.c -o main
        if grep -q 'libclang_rt' log; then fail "aarch64-macos $option -fsanitize=$sanitizer links a runtime"; fi
    done
done

runs 'aarch64-macos -Wl,-r -static-libsan' cc -target aarch64-macos -Wl,-r -static-libsan -fsanitize=undefined main.c -o main.o

prints_refusal() {
    expected=$1
    shift
    refuses "$* -###" "$expected" cc "$@" -### main.c -o refused
    grep -Eq '"(ld|ld64)\.lld"' log || fail "$* -### does not print the link"
    if [ -e refused ]; then fail "$* -### links"; fi
}
prints_refusal 'static AddressSanitizer runtime is not supported on darwin' -target aarch64-macos -fsanitize=address -static-libsan
prints_refusal "$unsupported" -target x86_64-macos -pg
for option in -O0 -r -dynamiclib; do
    refuses "aarch64-macos -static-libgcc $option" "unsupported option '-static-libgcc'" cc -target aarch64-macos -static-libgcc "$option" helper.c -o helper
done
prints_refusal "unsupported option '-static-libgcc'" -target x86_64-macos -static-libgcc
for option in -nostdlib -nodefaultlibs -static -c; do
    runs "aarch64-macos -static-libgcc $option" cc -target aarch64-macos -static-libgcc "$option" -### helper.c -o helper
    grep -q "argument unused during compilation: '-static-libgcc'" log || fail "aarch64-macos -static-libgcc $option does not say it is unused"
done
prints_refusal 'Profiling with -pg is not supported' -target x86_64-linux-musl -pg
prints_refusal 'MemorySanitizer is not supported' -target x86_64-linux-gnu -fsanitize=memory
prints_refusal 'AddressSanitizer is not supported' -target aarch64-windows-gnu -fsanitize=address
for target in x86_64-linux-gnu x86_64-windows-gnu; do
    refuses "$target -rtlib=unknown" "invalid runtime library name in argument '-rtlib=unknown'" cc -target "$target" -rtlib=unknown main.c -o main
    refuses "$target -unwindlib=unknown" "invalid unwind library name in argument '-unwindlib=unknown'" cc -target "$target" -unwindlib=unknown main.c -o main
    if [ "$target" = x86_64-windows-gnu ]; then
        runs "$target -rtlib=libgcc -unwindlib=libunwind" cc -target "$target" -rtlib=libgcc -unwindlib=libunwind main.c -o main
    else
        refuses "$target -rtlib=libgcc -unwindlib=libunwind" '--rtlib=libgcc requires --unwindlib=libgcc' cc -target "$target" -rtlib=libgcc -unwindlib=libunwind main.c -o main
    fi
    runs "$target -rtlib=libgcc -unwindlib=libgcc" cc -target "$target" -rtlib=libgcc -unwindlib=libgcc -### main.c -o main
    for option in -nostdlib -nodefaultlibs -c; do
        runs "$target $option -rtlib=unknown" cc -target "$target" "$option" -rtlib=unknown -unwindlib=unknown -### main.c -o main
    done
    runs "$target -rtlib=platform" cc -target "$target" -rtlib=unknown -rtlib=platform -### main.c -o main
    for name in none platform libunwind libgcc ''; do
        runs "$target -unwindlib=$name" cc -target "$target" "-unwindlib=$name" -### main.c -o main
    done
done
for target in x86_64-linux-gnu x86_64-windows-gnu aarch64-macos wasm32-freestanding; do
    unknown="invalid library name in argument '-stdlib=unknown'"
    refuses "$target -stdlib=unknown" "$unknown" cc -target "$target" -stdlib=unknown -c other.cpp -o other.o
    refuses "$target -stdlib=unknown and a link" "$unknown" c++ -target "$target" -stdlib=unknown -### other.o -o other
    for option in -nostdinc -nostdlibinc -nostdinc++; do
        runs "$target $option -stdlib=unknown" cc -target "$target" "$option" -stdlib=unknown -### -c other.cpp -o other.o
    done
    runs "$target -nostdlib++ -stdlib=unknown" c++ -target "$target" -nostdlib++ -stdlib=unknown -### other.o -o other
    runs "$target C -stdlib=unknown" cc -target "$target" -stdlib=unknown -### -c main.c -o main.o
    for name in libc++ libstdc++; do
        runs "$target -stdlib=$name" cc -target "$target" -stdlib=unknown "-stdlib=$name" -### -c other.cpp -o other.o
    done
done
runs '-stdlib=platform' cc -target x86_64-linux-gnu -stdlib=platform -### -c other.cpp -o other.o
refuses 'wasm32-freestanding -stdlib=platform' 'invalid library name' cc -target wasm32-freestanding -stdlib=platform -### -c other.cpp -o other.o

for option in -single_module -Wl,-single_module '-Xlinker -single_module' '-Wl,-undefined -Wl,dynamic_lookup -Wl,-single_module'; do
    # shellcheck disable=SC2086
    runs "$option" cc -target aarch64-macos -dynamiclib $option helper.c -o helper.dylib
    [ ! -s log ] || fail "$option prints $(head -n 1 log)"
done
for option in -Wl,-install_name,-single_module '-Wl,-install_name -Wl,-single_module' '-Xlinker -install_name -Xlinker -single_module'; do
    # shellcheck disable=SC2086
    runs "$option" cc -target aarch64-macos -dynamiclib $option helper.c -o helper.dylib -###
    grep -q '"-install_name" "-single_module"' log || fail "$option loses the name"
done
runs '-alias _f -single_module' cc -target aarch64-macos -dynamiclib -Wl,-dead_strip,-alias,_f,-single_module helper.c -o helper.dylib -###
grep -q '"-alias" "_f" "-single_module"' log || fail '-alias _f -single_module loses the name'
refuses 'x86_64-linux-gnu -single_module' 'argument unused' cc -target x86_64-linux-gnu -Werror -shared -single_module helper.c -o helper.so

for target in x86_64-linux-musl aarch64-macos x86_64-windows-gnu; do
    runs "$target -print-resource-dir" cc -target "$target" -print-resource-dir
    resources=$(tr -d '\r' < out)
    [ -f "$resources/include/stddef.h" ] || fail "$target -print-resource-dir names $resources"
    runs "$target -print-search-dirs" cc -target "$target" -print-search-dirs
    grep -Fq "libraries: =$resources" out || fail "$target -print-search-dirs: $(grep libraries out)"
    runs "$target -print-file-name" cc -target "$target" -print-file-name=include
    [ -f "$(tr -d '\r' < out)/stddef.h" ] || fail "$target -print-file-name=include names $(cat out)"
    runs "$target -resource-dir" cc -target "$target" -resource-dir=elsewhere -print-resource-dir
    [ "$(tr -d '\r' < out)" = elsewhere ] || fail "$target -resource-dir=elsewhere names $(cat out)"
    runs "$target -fbuiltin-module-map" cc -target "$target" -fmodules -fbuiltin-module-map -c main.c -###
    grep -q 'fmodule-map-file=.*module.modulemap' log || fail "$target -fbuiltin-module-map names no map"
done

refuses 'x86_64-linux-gnu -m32' "'-m32' chooses another target than 'x86_64-linux-gnu'; use -target i386-linux-gnu" cc -target x86_64-linux-gnu -m32 -c main.c -o refused
refuses 'x86_64-windows-gnu -m32' "unsupported target 'i386-windows-gnu' chosen by '-m32'" cc -target x86_64-windows-gnu -m32 -c main.c -o refused
refuses 'aarch64-macos -m32' "unsupported target 'arm-macos' chosen by '-m32'" cc -target aarch64-macos -m32 -c main.c -o refused
refuses 'x86_64-macos -m16' "unsupported target 'i386-macos' chosen by '-m16'" cc -target x86_64-macos -m16 -c main.c -o refused
runs 'x86_64-macos -m16 -m64' cc -target x86_64-macos -m16 -m64 -c main.c -o main.o
runs 'x86_64-linux-gnu -m16' cc -target x86_64-linux-gnu -m16 -ffreestanding -c main.c -o main.o
refuses 'x86_64-linux-musl -mx32' "'-mx32' chooses another target than 'x86_64-linux-musl'; use -target x86_64-linux-muslx32" cc -target x86_64-linux-musl -mx32 -c main.c -o refused
refuses 'x86_64-linux-gnu -mx32' "'-mx32' chooses another target than 'x86_64-linux-gnu'; use -target x86_64-linux-gnux32" cc -target x86_64-linux-gnu -mx32 -c main.c -o refused
runs 'x86_64-linux-gnu -m32 -m64' cc -target x86_64-linux-gnu -m32 -m64 -c main.c -o main.o
runs 'aarch64-macos -m64' cc -target aarch64-macos -m64 -c main.c -o main.o
for pair in 32:64 64:32; do
    width=${pair%:*}
    other=${pair#*:}
    refuses "wasm$width-freestanding -m$other" "'-m$other' chooses another target than 'wasm$width-freestanding'; use -target wasm$other-freestanding" \
        cc -target "wasm$width-freestanding" "-m$other" -c main.c -o refused
    runs "wasm$width-freestanding -m$width" cc -target "wasm$width-freestanding" "-m$width" -c main.c -o main.o
    runs "wasm$width-freestanding -m$other -m$width" cc -target "wasm$width-freestanding" "-m$other" "-m$width" -c main.c -o main.o
done
for option in -miphoneos-version-min=15 -mios-version-min=15 -mios-simulator-version-min=15 -mtvos-version-min=15 -mwatchos-version-min=8 \
    -mtargetos=ios15 -mtargetos=ios15-simulator -mtargetos=ios15-macabi -mtargetos=tvos15 -mtargetos=watchos8 -mtargetos=xros1; do
    refuses "$option" "unsupported target 'aarch64-.*' chosen by '$option'" cc -target arm64-apple-darwin "$option" -c main.c -o refused
    refuses "aarch64-macos $option" "unsupported target 'aarch64-.*' chosen by '$option'" cc -target aarch64-macos "$option" -c main.c -o refused
done
mkdir project project_tools project=2
for folder in project project_tools project=2; do echo 'int tool;' > "$folder/tool.c"; done
for file in project/data.s project_tools/data.s project_tools/data.S; do echo '.long 0' > "$file"; done
here=$PWD
case $(uname -s) in MINGW* | MSYS*) here=$(cygpath -alm "$here") ;; esac
names() {
    label=$1
    folder=$2
    expected=$3
    shift 3
    (export MSYS2_ARG_CONV_EXCL='*'; cd "$folder" && "$tonic" cc -target x86_64-linux-musl -g -S -emit-llvm -o - "$@") > out 2> log || fail "$label: $(head -n 3 log)"
    tr -d '\r' < out | sed 's#\\\\#/#g; s#\\5C#/#g' | grep -F -q "!DIFile(filename: $expected" || fail "$label: $(grep -F '!DIFile' out)"
}
names 'a file in the working directory' project '"tool.c", directory: ".", ' tool.c
names 'a full path in the working directory' project '"./tool.c", ' "$here/project/tool.c"
names 'a folder beside the working directory' project "\"$here/project_tools/tool.c\", " "$here/project_tools/tool.c"
names 'a working directory with an equals sign' project=2 '"tool.c", directory: ".", ' tool.c
names 'the root folder' "${here%%/*}/" "\"$here/project/tool.c\", " "$here/project/tool.c"
names 'a prefix map of the user' project '"tool.c", directory: "/source", ' "-fdebug-prefix-map=$here/project=/source" tool.c
names 'a compilation folder of the user' project '"tool.c", directory: "/build", ' -ffile-compilation-dir=/build tool.c
for map in '' "-fdebug-prefix-map=$here/project=/source"; do
    # shellcheck disable=SC2086
    (export MSYS2_ARG_CONV_EXCL='*'; cd project && "$tonic" cc -target x86_64-linux-musl -g -c "$here/project/data.s" -o data.o $map) > log 2>&1 || fail "debug information of an assembly file: $(head -n 3 log)"
    if grep -a -F -q "$here/project" project/data.o; then fail 'an assembly file names the working directory'; fi
done
grep -a -F -q /source project/data.o || fail 'an assembly file ignores the prefix map of the user'
for file in data.s data.S; do
    (cd project && "$tonic" cc -target x86_64-linux-musl -g -c "$here/project_tools/$file" -o data.o) > log 2>&1 || fail "debug information of $file: $(head -n 3 log)"
    LC_ALL=C tr -d '\r' < project/data.o | LC_ALL=C tr '\\\0' '/\n' > names
    grep -a -F -q "$here/project_tools" names || fail "$file in a folder beside the working directory loses its folder"
    if grep -a -q '^[./]*_tools' names; then fail "$file in a folder beside the working directory is recorded under _tools"; fi
done
stamp() {
    od -An -tx1 -j4 -N4 "$1" | tr -d ' \r\n'
}
echo '.long 0' > stamp.s
for source in stamp.s main.c; do
    runs "$source without a time stamp" cc -target x86_64-windows-gnu -c "$source" -o stamp.o
    [ "$(stamp stamp.o)" = 00000000 ] || fail "$source without a time stamp has $(stamp stamp.o)"
    runs "$source with a time stamp" cc -target x86_64-windows-gnu -mincremental-linker-compatible -c "$source" -o stamp.o
    [ "$(stamp stamp.o)" != 00000000 ] || fail "$source with -mincremental-linker-compatible has no time stamp"
done
runs '-mtargetos=macos14' cc -target arm64-apple-darwin -mtargetos=macos14 -c main.c -o main.o

sdk=$work/sdk
make_sdk "$sdk" frameworks.c
mkdir -p other/usr/include
echo '#include <stdio.h>' > no_header.c
echo '#include <cstdarg>' > empty_cxx.cpp
for arch in x86_64 aarch64; do
    for option in '-isysroot ' --sysroot=; do
        # shellcheck disable=SC2086
        runs "$arch-macos ${option}sdk" cc -target "$arch-macos" ${option}sdk frameworks.c -framework Sample -lextra -o frameworks
        # shellcheck disable=SC2086
        refuses "$arch-macos ${option}sdk stdio.h" "'stdio.h' file not found" cc -target "$arch-macos" ${option}sdk -c no_header.c -o no_header.o
    done
    refuses "$arch-macos headers of -isysroot" "'extra.h' file not found" cc -target "$arch-macos" -isysroot other --sysroot=sdk -c frameworks.c -o frameworks.o -Fsdk/System/Library/Frameworks
    runs "$arch-macos libraries of --sysroot" cc -target "$arch-macos" -isysroot other --sysroot=sdk -Fsdk/System/Library/Frameworks -Isdk/usr/include frameworks.c -framework Sample -lextra -o frameworks
    runs "$arch-macos -isysroot sdk -nostdlibinc" cc -target "$arch-macos" -isysroot sdk -nostdlibinc -c main.c -o main.o
    refuses "$arch-macos -isysroot sdk -nostdlibinc extra.h" "file not found" cc -target "$arch-macos" -isysroot sdk -nostdlibinc -c frameworks.c -o frameworks.o
    "$tonic" c++ -target "$arch-macos" -isysroot sdk -isystem sdk/usr/include -v -c empty_cxx.cpp -o empty_cxx.o 2>&1 |
        sed -n '/<\.\.\.> search starts here/,/End of search list/s/^ //p' | sed 's|.*/lib/libcxx/include$|libc++|; s|.*/lib/libcxxabi/include$|libc++abi|; s|.*/lib/include$|clang|; s|.*/lib/llvm/compiler-rt/include$|runtimes|' > order
    printf '%s\n' sdk/usr/include libc++ libc++abi sdk/usr/local/include clang runtimes 'sdk/System/Library/Frameworks (framework directory)' > expected
    cmp -s order expected || fail "$arch-macos -isysroot sdk searches: $(tr '\n' ',' < order)"
done
mkdir unnamed
echo '#include <stdio.h>
int main(void) { return puts("") < 0; }' > unnamed.c
for arch in x86_64 aarch64; do
    for option in '-isysroot ' '--sysroot='; do
        for before in '' "${option}sdk"; do
            name="$arch-macos $before $option"
            if [ "$option" = --sysroot= ]; then set -- --sysroot=; else set -- -isysroot ''; fi
            # shellcheck disable=SC2086
            runs "$name" cc -target "$arch-macos" $before "$@" unnamed.c -o unnamed/empty
            # shellcheck disable=SC2086
            if "$tonic" cc -target "$arch-macos" $before "$@" unnamed.c -o unnamed/empty '-###' 2>&1 | grep -E '"-isysroot"|"-syslibroot" "(sdk)?"'; then
                fail "$name names an SDK"
            fi
        done
    done
    env -u SDKROOT "$tonic" cc -target "$arch-macos" unnamed.c -o unnamed/program '-###' 2>&1 | sed 's/unnamed-[0-9a-f]*\.o/unnamed.o/g' > unnamed/own
    SDKROOT=$sdk "$tonic" cc -target "$arch-macos" unnamed.c -o unnamed/program '-###' 2>&1 | sed 's/unnamed-[0-9a-f]*\.o/unnamed.o/g' > unnamed/variable
    cmp -s unnamed/own unnamed/variable || fail "$arch-macos SDKROOT changes the commands"
    env -u SDKROOT "$tonic" cc -target "$arch-macos" unnamed.c -o unnamed/program && mv unnamed/program unnamed/own
    SDKROOT=$sdk "$tonic" cc -target "$arch-macos" unnamed.c -o unnamed/program || fail "$arch-macos with SDKROOT does not build"
    cmp -s unnamed/own unnamed/program || fail "$arch-macos SDKROOT changes the program"
    "$tonic" cc -target "$arch-macos" -isysroot sdk frameworks.c -framework Sample -lextra -o frameworks '-###' 2>&1 |
        grep -Fq '"-platform_version" "macos" "15.0.0" "14.2"' || fail "$arch-macos -isysroot sdk is not stamped with the version of the SDK"
done
runs 'x86_64-linux-musl -isysroot sdk' cc -target x86_64-linux-musl -isysroot sdk -c no_header.c -o no_header.o

if [ "$failures" -ne 0 ]; then
    echo "driver options: $failures failed" >&2
    exit 1
fi
echo 'driver options passed'
