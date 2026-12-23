#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
. "$here/rows.sh"
python=$(command -v python3 || command -v python)
output=$(mktemp -d)
sources=$output/sources
export MSYS2_ARG_CONV_EXCL=-L
trap 'rm -rf "$output"' EXIT
mkdir "$sources"
cd "$sources"

failures=0
fail() {
    echo "link-defaults: $*" >&2
    failures=$((failures + 1))
}
links() {
    label=$1
    shift
    "$tonic" "$@" 2> log || fail "$label: $(head -n 3 log)"
}
refuses() {
    label=$1
    expected=$2
    shift 2
    if "$tonic" "$@" 2> log; then
        fail "$label: linked"
    elif ! grep -q -- "$expected" log; then
        fail "$label: $(head -n 3 log)"
    fi
}
needs_interpreter() {
    if grep -aq '/ld-musl-' "$1"; then echo yes; else echo no; fi
}

echo 'void _start(void) { for (;;) {} }' > start.c
echo 'int main(void) { return 0; }' > main.c
echo 'int puts(const char *); void _start(void) { puts("x"); for (;;) {} }' > libc.c
echo 'int puts(const char *); int main(void) { return puts("x"); }' > uses.c
echo 'int helper(void) { return 7; }' > helper.c
echo 'volatile unsigned __int128 value = 9;
void _start(void) { value = value / value; for (;;) {} }' > divide.c
echo '__SIZE_TYPE__ strlen(const char *); const char *volatile text = "x"; volatile __SIZE_TYPE__ length;
void _start(void) { length = strlen(text); for (;;) {} }' > length.c
echo 'int helper(void); int main(void) { return helper() - 7; }' > use_helper.c
echo '#include <string>
int main() { return static_cast<int>(std::to_string(1).size()) - 1; }' > string.cpp
cat > syscall.h <<'EOS'
static long call(long number, long first, const void *second, long third) {
#if defined(__x86_64__)
    long result;
    __asm__ volatile("syscall" : "=a"(result) : "a"(number), "D"(first), "S"(second), "d"(third) : "rcx", "r11", "memory");
    return result;
#else
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = first;
    register const void *x1 __asm__("x1") = second;
    register long x2 __asm__("x2") = third;
    __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
#endif
}
static void print(const char *text, long size) {
#if defined(__x86_64__)
    call(1, 1, text, size);
#else
    call(64, 1, text, size);
#endif
}
static void leave(long status) {
#if defined(__x86_64__)
    call(60, status, 0, 0);
#else
    call(93, status, 0, 0);
#endif
    for (;;) {}
}
EOS
cat > raw.c <<'EOS'
#include "syscall.h"
void _start(void) {
    print("raw\n", 4);
    leave(7);
}
EOS
cat > table.c <<'EOS'
#include "syscall.h"
static const char *const volatile table[] = {"ta", "ble\n"};
void _start(void) {
    print(table[0], 2);
    print(table[1], 4);
    leave(7);
}
EOS
cat > wide.c <<'EOS'
#include <windows.h>
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show) {
    (void)instance; (void)previous; (void)command;
    return show == -1;
}
EOS
cat > gui.c <<'EOS'
#include <windows.h>
#include <commdlg.h>
int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, PSTR command, int show) {
    (void)instance; (void)previous; (void)command; (void)show;
    return GetStockObject(NULL_BRUSH) && CommDlgExtendedError() == 0 ? 7 : 1;
}
EOS
echo '#include <wchar.h>
int wmain(int count, wchar_t **arguments) { return count == 1 && arguments[0][0] ? 7 : 1; }' > wide_main.c
host_library=
if [ "$host_os" = linux ]; then
    for directory in "/usr/lib/$host_arch-linux-gnu" "/lib/$host_arch-linux-gnu" /usr/lib64 /lib64 /usr/lib /lib; do
        for name in libcrypt.so.1 libselinux.so.1 libzstd.so.1 libz.so.1; do
            if [ -z "$host_library" ] && [ -f "$directory/$name" ]; then host_library=$name; fi
        done
    done
    if [ -z "$host_library" ]; then fail 'this host has no library to look for'; fi
fi
cat > unwind.c <<'EOS'
int _Unwind_Backtrace(int (*)(void *, void *), void *);
static int frame(void *context, void *data) { (void)context; (void)data; return 0; }
int main(void) { return _Unwind_Backtrace(frame, 0) == 99; }
EOS
cat > distribute.py <<'EOS'
import json
import subprocess
import sys
with open(sys.argv[-1], encoding="utf-8") as file:
    plan = json.load(file)
for job in plan["jobs"]:
    subprocess.run(plan["common"]["args"] + job["args"], check=True)
with open("distributed", "w", encoding="utf-8") as file:
    print(len(plan["jobs"]), file=file)
EOS
cat > export.cpp <<'EOS'
#include <stdexcept>
#include <string>
#if defined(_WIN32)
__declspec(dllexport)
#endif
std::string attempt(int value) {
    try {
        throw std::runtime_error(std::to_string(value));
    } catch (const std::exception &error) {
        return error.what();
    }
}
EOS
echo '#include <string>
std::string attempt(int value);
int main() { return attempt(42) == "42" ? 0 : 1; }' > import.cpp
echo 'void mark(void) {}' > mark.c
echo 'void mark(void); int main(void) { mark(); return 0; }' > marked.c
cat > forced.c <<'EOS'
#include <stdio.h>
#include <stdlib.h>
#include <unwind.h>
static struct _Unwind_Exception exception;
static int cleaned;
static void clean(int *value) { cleaned = *value; }
static _Unwind_Reason_Code stop(int version, _Unwind_Action actions, _Unwind_Exception_Class kind,
                                struct _Unwind_Exception *raised, struct _Unwind_Context *context, void *data) {
    (void)version; (void)kind; (void)raised; (void)context; (void)data;
    if (!cleaned && !(actions & _UA_END_OF_STACK)) return _URC_NO_REASON;
    printf("cleaned=%d\n", cleaned);
    fflush(stdout);
    _Exit(cleaned == 7 ? 7 : 1);
}
static void forced(void) {
    int value __attribute__((cleanup(clean))) = 7;
    _Unwind_ForcedUnwind(&exception, stop, 0);
    printf("returned with %d\n", value);
}
int main(void) { forced(); return 2; }
EOS
cat > parallel.c <<'EOS'
int main(void) {
    int sum = 0;
#pragma omp parallel
    sum++;
    return sum == 1 ? 7 : 1;
}
EOS
cat > omp.c <<'EOS'
#include <stdarg.h>
void __kmpc_fork_call(void *location, int count, void (*body)(int *, int *, ...), ...) {
    int thread = 0;
    va_list arguments;
    va_start(arguments, body);
    if (count == 1) ((void (*)(int *, int *, void *))body)(&thread, &thread, va_arg(arguments, void *));
    va_end(arguments);
}
EOS
echo '#include <winsock2.h>
int main(void) { return WSACleanup() == 0; }' > socket.c

without_libraries() {
    target=$1
    arch=$2
    links "$target -nostdlib" cc -target "$target" -nostdlib start.c -o start
    links "$target -nostdlib raw" cc -target "$target" -nostdlib raw.c -o "raw-$target"
    image=$("$python" -B "$here/image.py" "raw-$target" 2>&1) || true
    case $image in
    *'interpreter=none needed=none'*) ;;
    *) fail "$target -nostdlib made $image" ;;
    esac
    status=0
    printed=$(run_target "$target" "$work" "./raw-$target" 2>&1) || status=$?
    if [ "$status" -eq 77 ]; then
        if [ "$arch-linux" = "$host_arch-$host_os" ]; then fail "$target -nostdlib did not run on this host"; fi
    elif [ "$status" -ne 7 ] || [ "$printed" != raw ]; then
        fail "$target -nostdlib exited with $status and printed '$printed'"
    fi
    links "$target -nostartfiles" cc -target "$target" -nostartfiles libc.c -o start
    links "$target -nostdlib -lc" cc -target "$target" -nostdlib libc.c -lc -o start
    refuses "$target -nostdlib" puts cc -target "$target" -nostdlib libc.c -o start
    refuses "$target -nodefaultlibs" puts cc -target "$target" -nodefaultlibs uses.c -o start
    refuses "$target -nolibc" puts cc -target "$target" -nolibc uses.c -o start
    refuses "$target -nostdlib++" 'undefined symbol' c++ -target "$target" -nostdlib++ string.cpp -o start
    for library in gcc gcc_s gcc_eh atomic; do
        links "$target -l$library" cc -target "$target" main.c "-l$library" -o main
    done
    links "$target -Wl,-lgcc_s" cc -target "$target" main.c -Wl,--as-needed,-lgcc_s,--no-as-needed -o main
    for library in gcc_s gcc_eh; do
        links "$target unwinding with -l$library" cc -target "$target" unwind.c "-l$library" -o main
    done
    links "$target -unwindlib=libunwind" cc -target "$target" unwind.c -rtlib=compiler-rt -unwindlib=libunwind -o main
    "$tonic" cc -target "$target" -### main.c -o main 2> trace
    if grep -Eq '"-L/(usr/)?lib' trace; then
        fail "$target searches the host's libraries"
    fi
    if [ -n "$host_library" ]; then
        refuses "$target -l:$host_library" 'unable to find library' cc -target "$target" main.c "-l:$host_library" -o main
    fi
    for linker in mold bfd gold; do
        refuses "$target -fuse-ld=$linker" "invalid linker name in argument '-fuse-ld=$linker'" cc -target "$target" "-fuse-ld=$linker" main.c -o main
    done
    links "$target -fuse-ld=lld" cc -target "$target" -fuse-ld=lld main.c -o main
    links "$target -v" cc -target "$target" -v main.c -o main
    grep -Eq ' ld\.lld .* -o main ' log || fail "$target -v does not print the link"
}

needs() {
    label="$target $1 $2 $3"
    expected=$4
    reason=
    if [ "$1" = c++ ]; then reason=": tonic's own C++ library is inside the program, so it needs neither libstdc++ nor an unused libm"; fi
    # shellcheck disable=SC2086
    links "$label" "$1" -target "$target" "$2" $3 -o needed
    case $("$python" -B "$here/image.py" needed) in
    *" needed=$expected "*) ;;
    *) fail "$label needs $("$python" -B "$here/image.py" needed), not $expected$reason" ;;
    esac
}

unwinder_needed() {
    target=$1
    unwinder=libgcc_s.so.1,libc.so.6
    loader=
    case $target in x86_64-*) loader=,ld-linux-x86-64.so.2 ;; esac
    echo 'int main() { try { throw 1; } catch (int) { return 0; } }' > throw.cpp
    echo 'int main() { return 0; }' > main.cpp
    for options in '' -lgcc; do
        needs cc main.c "$options" libc.so.6
        needs c++ main.cpp "$options" "$unwinder"
    done
    for options in -lgcc_s '-lgcc_s -lgcc' -shared-libgcc; do
        needs cc main.c "$options" "$unwinder"
        needs c++ main.cpp "$options" "$unwinder"
    done
    needs cc main.c '-Wl,--as-needed -lgcc_s' libc.so.6
    needs c++ main.cpp '-Wl,--as-needed -lgcc_s' libc.so.6
    for options in '' -lgcc -lgcc_s '-lgcc_s -lgcc' -shared-libgcc '-Wl,--as-needed -lgcc_s'; do
        needs cc unwind.c "$options" "$unwinder"
        needs c++ throw.cpp "$options" "$unwinder$loader"
    done
}

relocatable() {
    target=$1
    arch=$2
    links "$target divide.o" cc -target "$target" -ffreestanding -c divide.c -o divide.o
    for option in -pie -no-pie -static; do
        links "$target -r $option" cc -target "$target" -r "$option" divide.o -o part.o
    done
    links "$target -r" cc -target "$target" -r divide.o -o part.o
    links "$target helper.o" cc -target "$target" -c helper.c -o helper.o
    links "$target -r helper.o" cc -target "$target" -r helper.o -o driver.o
    for word in -Wl,-r '-Xlinker --relocatable'; do
        for options in '' -nostdlib '-nostdlib -no-pie' '-nostdlib -pie'; do
            rm -f word.o
            # shellcheck disable=SC2086
            links "$target $word $options" cc -target "$target" $options $word helper.o -o word.o
            cmp word.o driver.o || fail "$target $word $options differs from -r"
        done
    done
    links "$target after -Wl,-r" cc -target "$target" use_helper.c word.o -o main
    refuses "$target after -r" __udivti3 cc -target "$target" -nostdlib part.o -o start
    links "$target -r -lgcc" cc -target "$target" -r -nostdlib divide.o -lgcc -o part.o
    links "$target after -r -lgcc" cc -target "$target" -nostdlib part.o -o start
}

without_libc() {
    arch=$1
    target=$arch-linux-gnu
    case $arch in
    x86_64) interpreter=/lib64/ld-linux-x86-64.so.2 ;;
    aarch64) interpreter=/lib/ld-linux-aarch64.so.1 ;;
    esac
    for option in -nostdlib '-nodefaultlibs -nostartfiles' '-nolibc -nostartfiles'; do
        rm -f table
        # shellcheck disable=SC2086
        links "$target $option -pie" cc -target "$target" $option -fPIE -pie table.c -o table
        image=$("$python" -B "$here/image.py" table 2>&1) || true
        case $image in
        *"interpreter=$interpreter "*) ;;
        *) fail "$target $option -pie made $image" ;;
        esac
        status=0
        printed=$(run_target "$target" "$work" ./table 2>&1) || status=$?
        if [ "$status" -eq 77 ]; then
            if [ "$arch-linux" = "$host_arch-$host_os" ]; then fail "$target $option -pie did not run on this host"; fi
        elif [ "$status" -ne 7 ] || [ "$printed" != table ]; then
            fail "$target $option -pie exited with $status and printed '$printed'"
        fi
    done
    links "$target -nostdlib -static-pie" cc -target "$target" -nostdlib -fPIE -static-pie table.c -o table
    image=$("$python" -B "$here/image.py" table 2>&1) || true
    case $image in
    *'interpreter=none '*) ;;
    *) fail "$target -nostdlib -static-pie made $image" ;;
    esac
}

static_libc() {
    arch=$1
    target=$arch-linux-musl
    links "$target -r -lc" cc -target "$target" -r -nostdlib -ffreestanding length.c -lc -o part.o
    links "$target after -r -lc" cc -target "$target" -nostdlib part.o -o start
    refuses "$arch-linux-gnu -r -lc" 'glibc requires dynamic linking' cc -target "$arch-linux-gnu" -r length.c -lc -o part.o
    refuses "$arch-linux-gnu -shared -static" 'glibc requires dynamic linking' cc -target "$arch-linux-gnu" -shared -static uses.c -o uses.so
    links "$arch-linux-gnu unclosed -Bstatic" cc -target "$arch-linux-gnu" uses.c -Wl,-Bstatic -o main
    links "$arch-linux-musl unclosed -Bstatic" cc -target "$arch-linux-musl" -dynamic uses.c -Wl,-Bstatic -o main
    links "$arch-linux-musl -shared -static" cc -target "$arch-linux-musl" -shared -static -fPIC uses.c -o uses.so
    refuses "$arch-linux-gnu -static" 'glibc requires dynamic linking' cc -target "$arch-linux-gnu" -static main.c -o main
}

shared_library() {
    arch=$1
    target=$arch-linux-musl
    mkdir shared script
    links "$target -shared" cc -target "$target" -shared -fPIC helper.c -o shared/libhelper.so
    links "$target file.so" cc -target "$target" use_helper.c shared/libhelper.so -o by-path
    links "$target -l" cc -target "$target" use_helper.c -Lshared -lhelper -o by-name
    links "$target -pie -l" cc -target "$target" -fPIE -pie use_helper.c -Lshared -lhelper -o by-name-pie
    echo 'GROUP ( libhelper.so )' > script/libscripted.so
    links "$target linker script" cc -target "$target" use_helper.c -Lscript -Lshared -lscripted -o by-script
    for program in by-path by-name by-name-pie by-script; do
        if [ ! -f "$program" ] || [ "$(needs_interpreter "$program")" != yes ]; then
            fail "$target $program is not dynamic"
        fi
    done
    links "$target helper.o" cc -target "$target" -c helper.c -o helper.o
    links "$target libhelper.a" ar rcs shared/libhelper.a helper.o
    links "$target -static -l" cc -target "$target" -static use_helper.c -Lshared -lhelper -o by-archive
    links "$target -Bstatic -l" cc -target "$target" use_helper.c -Lshared -Wl,-Bstatic -lhelper -Wl,-Bdynamic -o by-mode
    for program in by-archive by-mode; do
        if [ ! -f "$program" ] || [ "$(needs_interpreter "$program")" != no ]; then
            fail "$target $program is not static"
        fi
    done
}

own_library() {
    target=$1
    library=$2
    mkdir own
    links "$target own helper.o" cc -target "$target" -c helper.c -o own/helper.o
    links "$target own lib$library.a" ar rcs "own/lib$library.a" own/helper.o
    links "$target own -l$library" cc -target "$target" use_helper.c -Lown "-l$library" -o own/main.exe
    case $target in
    *-macos) ;;
    *) links "$target own -Xlinker -l" cc -target "$target" use_helper.c -Lown -Xlinker -l -Xlinker "$library" -o own/main.exe ;;
    esac
    links "$target -Xlinker -l" cc -target "$target" main.c -Xlinker -l -Xlinker "$library" -o own/main.exe
    for option in -Wl,-Lown -Wl,-L,own '-Xlinker -L -Xlinker own'; do
        # shellcheck disable=SC2086
        links "$target $option -l$library" cc -target "$target" use_helper.c $option "-l$library" -o own/main.exe
    done
    case $target in *-linux-*) ;; *) return ;; esac
    for name in -library-path --library-path; do
        for option in "-Wl,$name=own" "-Wl,$name,own" "-Wl,$name -Wl,own" "-Xlinker $name -Xlinker own"; do
            # shellcheck disable=SC2086
            links "$target $option -l$library" cc -target "$target" use_helper.c $option "-l$library" -o own/main.exe
        done
    done
    for option in "-Wl,-l,$library" "-Wl,-l -Wl,$library" "-Xlinker -l -Xlinker $library" "-Wl,-library=$library" "-Wl,-library,$library" \
        "-Wl,--library,$library" "-Xlinker --library -Xlinker $library" "-Wl,--as-needed,--library -Wl,$library,--no-as-needed"; do
        # shellcheck disable=SC2086
        links "$target own $option" cc -target "$target" use_helper.c -Lown $option -o own/main.exe
        # shellcheck disable=SC2086
        links "$target $option" cc -target "$target" main.c $option -o own/main.exe
    done
}

windows_and_macos() {
    arch=$1
    refuses "$arch-windows-gnu -nostdlib" puts cc -target "$arch-windows-gnu" -nostdlib uses.c -o main.exe
    refuses "$arch-macos -nostdlib" puts cc -target "$arch-macos" -nostdlib uses.c -o main
    for flag in -nodefaultlibs -nolibc; do
        refuses "$arch-windows-gnu $flag" puts cc -target "$arch-windows-gnu" "$flag" -nostartfiles uses.c -o main.exe
        refuses "$arch-macos $flag" puts cc -target "$arch-macos" "$flag" uses.c -o main
    done
    links "$arch-windows-gnu -municode wWinMain" cc -target "$arch-windows-gnu" -municode wide.c -o wide.exe
    refuses "$arch-windows-gnu wWinMain without -municode" WinMain cc -target "$arch-windows-gnu" wide.c -o wide.exe
    links "$arch-windows-gnu -municode wmain" cc -target "$arch-windows-gnu" -municode wide_main.c -o wide_main.exe
    links "$arch-windows-gnu -mwindows" cc -target "$arch-windows-gnu" -mwindows gui.c -o gui.exe
    links "$arch-windows-gnu -lonecore" cc -target "$arch-windows-gnu" uses.c -lonecore -o onecore.exe
    links "$arch-windows-gnu -mwindows -lonecore" cc -target "$arch-windows-gnu" gui.c -mwindows -lonecore -o gui.exe
    links "$arch-windows-gnu -lwindowsapp" cc -target "$arch-windows-gnu" uses.c -lwindowsapp -o app.exe
    links "$arch-windows-gnu C++ -lwindowsapp" c++ -target "$arch-windows-gnu" string.cpp -lwindowsapp -o string.exe
    links "$arch-windows-gnu -mwindows -lwindowsapp" cc -target "$arch-windows-gnu" -mwindows main.c -lwindowsapp -o app.exe -###
    for library in advapi32 comdlg32 gdi32 kernel32 ntdll shell32 user32; do
        if grep -Fq "\"$library.lib\"" log; then fail "$arch-windows-gnu -lwindowsapp also links $library"; fi
    done
    links "$arch-windows-gnu C library by name" cc -target "$arch-windows-gnu" -nodefaultlibs uses.c -l:libpthread.a -lmsvcrt -lgcc -o named.exe
    refuses "$arch-windows-gnu without -mwindows" 'undefined symbol' cc -target "$arch-windows-gnu" gui.c -o no-gui.exe
    if [ "$arch-$host_os" = "$host_arch-windows" ]; then
        status=0
        ./gui.exe || status=$?
        [ "$status" -eq 7 ] || fail "$arch-windows-gnu -mwindows exited with $status"
        status=0
        ./wide_main.exe || status=$?
        [ "$status" -eq 7 ] || fail "$arch-windows-gnu wmain exited with $status"
    fi
    refuses "$arch-windows-gnu -nostartfiles" mainCRTStartup cc -target "$arch-windows-gnu" -nostartfiles main.c -o main.exe
    links "$arch-macos -nostartfiles" cc -target "$arch-macos" -nostartfiles main.c -o main
    refuses "$arch-windows-gnu -nostdlib++" 'undefined symbol' c++ -target "$arch-windows-gnu" -nostdlib++ string.cpp -o main.exe
    refuses "$arch-macos -nostdlib++" 'undefined symbol' c++ -target "$arch-macos" -nostdlib++ string.cpp -o main
}

distributed() {
    target=$1
    links "$target distributed ThinLTO" cc -target "$target" -O2 -flto=thin "-fthinlto-distributor=$python" -Xthinlto-distributor=distribute.py use_helper.c helper.c -o main
    [ "$(cat distributed 2>&1 | tr -d '\r')" = 2 ] || fail "$target distributed ThinLTO compiled $(cat distributed 2>&1) files of 2"
}

searched() {
    grep -o '"-L[^"]*"' log | grep -Ev '[/\\]lib[/\\]+libc[/\\]+(musl|glibc)[/\\]+empty"$' | tr '\n' ' '
}
searches() {
    target=$1
    for option in -O0 --sysroot=; do
        links "$target $option -###" cc -target "$target" "$option" -### main.c -o main
        [ -z "$(searched)" ] || fail "$target $option searches $(searched)"
    done
    links "$target -L/usr/lib -###" cc -target "$target" -L/usr/lib -### main.c -o main
    [ "$(searched)" = '"-L/usr/lib" ' ] || fail "$target -L/usr/lib searches $(searched)"
}

arguments() {
    tr -d '"' < "$1" | grep -e '-o dry\.exe' | tr ' ' '\n' | grep -v '^-L' | sed -E 's|.*[/\\]||; s/^lib([a-z_+]+[0-9]*)\.(a|so)$/-l\1/'
}

dry_run() {
    target=$1
    links "$target dry.o" cc -target "$target" -c main.c -o dry.o
    for option in -O0 -shared -r; do
        case $target$option in *windows*-r | *macos*-r | wasm*-shared) continue ;; esac
        rm -f dry.exe
        TONIC_GLOBAL_CACHE_DIR=$work/untouched "$tonic" cc -target "$target" "$option" dry.o -o dry.exe '-###' 2> dry.log || fail "$target $option -###: $(head -n 3 dry.log)"
        if [ -e dry.exe ] || [ -e untouched ]; then
            fail "$target $option -### writes files"
        fi
        links "$target $option -v" cc -target "$target" "$option" dry.o -o dry.exe -v
        arguments dry.log > dry.arguments
        arguments log > real.arguments
        [ -s dry.arguments ] && cmp dry.arguments real.arguments || fail "$target $option -### prints another link: $(diff dry.arguments real.arguments | head -n 5)"
    done
}

verbose_libraries() {
    target=$1
    shift
    links "$target object" c++ -target "$target" -fPIC -c export.cpp -o export.o
    "$tonic" c++ -target "$target" "$@" -shared -v export.o -o whole.so 2>&1 | grep -- '-L' > printed || fail "$target -v prints no link"
    startup=
    libraries=
    seen=
    : > folders
    for word in $(cat printed); do
        case $word in
        export.o) seen=yes ;;
        -L*) printf '%s\n' "${word#-L}" >> folders ;;
        -l*)
            libraries="$libraries $word"
            found=
            while IFS= read -r folder; do
                [ ! -f "$folder/lib${word#-l}.a" ] && [ ! -f "$folder/lib${word#-l}.so" ] || found=yes
            done < folders
            [ -n "$found" ] || fail "$target -v names $word, which is in none of its folders"
            ;;
        *.o) [ -n "$seen" ] || startup="$startup $word" ;;
        esac
    done
    shared=libexport.so
    case $target in
    *-musl) expected=' -lc++abi -lc++ -lunwind -lc -lcompiler_rt' ;;
    *-linux-gnu)
        unwinder=-lgcc_s
        if [ "${1:-}" = -static-libgcc ]; then unwinder=-lunwind; fi
        expected=" -lc++abi -lc++ $unwinder -lm -lc -lresolv -lpthread -ldl -lrt -lutil -lcompiler_rt"
        ;;
    *-windows-*)
        shared=libexport.dll
        expected=' -lc++abi -lc++ -lunwind -lmingw32 -lcompiler_rt'
        ;;
    *-macos) expected=' -lc++abi -lc++ -lcompiler_rt' ;;
    esac
    [ "$libraries" = "$expected" ] || fail "$target -v names$libraries, not$expected"
    case $target in *-macos) return ;; esac
    # shellcheck disable=SC2086
    links "$target from the libraries -v names" c++ -target "$target" -shared -nostdlib $startup export.o $libraries -o "$shared"
    links "$target with that library" c++ -target "$target" import.cpp "$shared" -o import
    case $target in
    *-linux-gnu)
        links "$target -nostdlib++ from -v" c++ -target "$target" -shared -nostdlib++ export.o $libraries -o again.so
        links "$target -rtlib=compiler-rt" c++ -target "$target" "$@" -rtlib=compiler-rt export.cpp import.cpp -o main
        ;;
    esac
    case $target in
    *-linux-*) grep -aq 'libc\.so' libexport.so || fail "$target library does not name libc" ;;
    esac
}

own_folder() {
    target=$1
    mkdir mine
    links "$target mark.o" cc -target "$target" -c mark.c -o mark.o
    links "$target marked.o" cc -target "$target" -c marked.c -o marked.o
    for name in unwind c++ m ld; do
        "$tonic" ar rcs "mine/lib$name.a" mark.o || fail "$target ar"
    done
    case $target in
    *-macos)
        for option in -Wl,-weak-lc++ -Wl,-hidden-lc++ -Wl,-needed-lc++; do
            links "$target $option in the user's folder" c++ -target "$target" marked.o -Lmine "$option" -o marked
        done
        rm mine/*
        links "$target libc++.dylib" cc -target "$target" -dynamiclib mark.c -Wl,-install_name,/unwanted/libc++.dylib -o mine/libc++.dylib
        links "$target -search_dylibs_first" c++ -target "$target" string.cpp -Lmine -Wl,-search_dylibs_first -o searched
        ! grep -aq /unwanted/ searched || fail "$target -search_dylibs_first links a library nobody named"
        ;;
    *)
        for option in -l:libunwind.a -l:libc++.a; do
            links "$target $option in the user's folder" c++ -target "$target" marked.o -Lmine "$option" -o marked
        done
        ;;
    esac
    case $target in
    *-linux-gnu)
        echo 'INPUT(-lm)' > mine/libviam.so
        links "$target INPUT(-lm) in the user's folder" cc -target "$target" marked.o -Lmine -lviam -o marked
        links "$target -lld in the user's folder" cc -target "$target" marked.o -Lmine -lld -o marked
        ;;
    esac
}

optimizer() {
    target=$1
    mkdir optimizer
    path=$PATH
    printf '#!/bin/sh\nexit 9\n' > optimizer/wasm-opt
    cp optimizer/wasm-opt optimizer/wasm-opt.exe
    chmod +x optimizer/wasm-opt optimizer/wasm-opt.exe
    links "$target -O2" cc -target "$target" -O2 -Wl,--export-all helper.c -o linked.wasm
    cp linked.wasm plain.wasm
    PATH=$work/optimizer:$path
    links "$target -O2 with wasm-opt on PATH" cc -target "$target" -O2 -Wl,--export-all helper.c -o linked.wasm
    PATH=$path
    cmp plain.wasm linked.wasm || fail "$target depends on the host's wasm-opt"
}

runs() {
    runs_label=$1 runs_target=$2 runs_expected=$3 runs_program=$4
    runs_status=0
    run_target "$runs_target" "$work" "$runs_program" > printed 2>&1 || runs_status=$?
    runs_printed=$(tr -d '\r' < printed)
    if [ "$runs_status" -eq 77 ]; then
        if [ "${runs_target%-*}" = "$host_arch-$host_os" ]; then fail "$runs_label did not run on this host"; fi
    elif [ "$runs_status" -ne 7 ] || [ "$runs_printed" != "$runs_expected" ]; then
        fail "$runs_label exited with $runs_status and printed '$runs_printed'"
    fi
}

unwinder_and_openmp() {
    target=$1
    program=$target
    limit=-Wl,--error-limit=0
    intel=-liomp5$
    case $target in
    *-windows-*) program=$target.exe intel=-liomp5md$ ;;
    *-macos) limit=-nodefaultlibs ;;
    esac
    links "$target C with cleanups" cc -target "$target" -fexceptions forced.c -o "forced-$program"
    runs "$target C with cleanups" "$target" cleaned=7 "./forced-$program"
    case $target in
    *-macos) ;;
    *)
        for option in -nodefaultlibs -unwindlib=none; do
            refuses "$target $option leaves out the unwinder" _Unwind_ForcedUnwind cc -target "$target" -fexceptions "$option" -Wl,--error-limit=0 forced.c -o left-out
        done
        ;;
    esac
    links "$target OpenMP object" cc -target "$target" -fopenmp -c parallel.c -o parallel.o
    refuses "$target OpenMP without its library" -lomp cc -target "$target" -fopenmp parallel.o -o left-out
    refuses "$target libiomp5" "$intel" cc -target "$target" -fopenmp=libiomp5 parallel.o -o left-out
    refuses "$target an unknown OpenMP library" "unsupported argument 'libother'" cc -target "$target" -fopenmp=libother parallel.o -o left-out
    refuses "$target OpenMP with -nodefaultlibs" __kmpc_fork_call cc -target "$target" -fopenmp -nodefaultlibs "$limit" parallel.o -o left-out
    mkdir -p "openmp-$target"
    links "$target OpenMP stand-in" cc -target "$target" -c omp.c -o omp.o
    rm -f "openmp-$target/libomp.a"
    "$tonic" ar rcs "openmp-$target/libomp.a" omp.o || fail "$target ar"
    links "$target OpenMP" cc -target "$target" -fopenmp parallel.c "-Lopenmp-$target" -o "parallel-$program"
    runs "$target OpenMP" "$target" '' "./parallel-$program"
    case $target in
    *-linux-*)
        links "$target -static-openmp" cc -target "$target" -fopenmp -static-openmp parallel.c "-Lopenmp-$target" -o "parallel-$program"
        links "$target shared OpenMP stand-in" cc -target "$target" -shared omp.o -Wl,-soname,libomp.so -o "openmp-$target/libomp.so"
        links "$target shared OpenMP" cc -target "$target" -fopenmp parallel.c "-Lopenmp-$target" -o left-out
        image=$("$python" -B "$here/image.py" left-out 2>&1) || true
        case $image in *libomp.so*) ;; *) fail "$target OpenMP does not name libomp.so: $image" ;; esac
        links "$target -static-openmp beside a shared library" cc -target "$target" -fopenmp -static-openmp parallel.c "-Lopenmp-$target" -o left-out
        image=$("$python" -B "$here/image.py" left-out 2>&1) || true
        case $image in *libomp.so*) fail "$target -static-openmp names libomp.so" ;; esac
        ;;
    esac
}

names() {
    label=$1
    shift
    "$tonic" cc "$@" > named 2> log || fail "$label: $(head -n 3 log)"
    named=$(tr -d '\r' < named)
}
names_file() {
    names "$@"
    case $named in
    /* | [A-Za-z]:*) [ ! -f "$named" ] || return 0 ;;
    esac
    fail "$label names $named"
}

file_names() {
    target=$1
    names_file "$target -print-libgcc-file-name" -target "$target" -print-libgcc-file-name
    links "$target \$(-print-libgcc-file-name)" cc -target "$target" main.c "$named" -o main.exe
    files='libc++.a libc++abi.a libclang_rt.profile.a'
    case $target in
    *-musl) files="$files crt1.o Scrt1.o libc.a libc.so libunwind.a libclang_rt.builtins.a" ;;
    *-gnu) files="$files libunwind.a libclang_rt.builtins.a" ;;
    esac
    case $target in
    *-linux-gnu) files="$files crt1.o Scrt1.o libc_nonshared.a libc.so libm.so libpthread.so" ;;
    *-windows-gnu) files="$files crt2.o dllcrt2.o libmingw32.a libws2_32.a libkernel32.a" ;;
    esac
    for file in $files; do names_file "$target -print-file-name=$file" -target "$target" "-print-file-name=$file"; done
    names_file "$target -print-file-name=libc++.modules.json" -target "$target" -print-file-name=libc++.modules.json
    manifest=$named
    names "$target -print-library-module-manifest-path" -target "$target" -print-library-module-manifest-path
    [ "$named" = "$manifest" ] || fail "$target -print-library-module-manifest-path names $named"
    for file in libnobody.a nobody.o; do
        names "$target -print-file-name=$file" -target "$target" "-print-file-name=$file"
        [ "$named" = "$file" ] || fail "$target -print-file-name=$file names $named"
    done
}

named_files() {
    arch=$1
    names_file "$arch-linux-musl builtins" -target "$arch-linux-musl" -print-libgcc-file-name
    links "$arch-linux-musl divide.c with the builtins it names" cc -target "$arch-linux-musl" -nostdlib divide.c "$named" -o start
    names_file "$arch-linux-gnu libm.so" -target "$arch-linux-gnu" -print-file-name=libm.so
    links "$arch-linux-gnu with the libm.so it names" cc -target "$arch-linux-gnu" main.c "$named" -o main
    names_file "$arch-windows-gnu ws2_32" -target "$arch-windows-gnu" -print-file-name=libws2_32.a
    links "$arch-windows-gnu with the ws2_32 it names" cc -target "$arch-windows-gnu" socket.c "$named" -o main.exe
    names "$arch-linux-gnu.2.34 libpthread.so" -target "$arch-linux-gnu.2.34" -print-file-name=libpthread.so
    [ "$named" = libpthread.so ] || fail "$arch-linux-gnu.2.34 -print-file-name=libpthread.so names $named"
}

named_in_source() {
    printf '#pragma comment(lib, "%s")\nint main(void) { return 0; }\n' "$1" > named.c
}
libraries_in_source() {
    target=$1
    shift
    for library in "$@"; do
        named_in_source "$library"
        links "$target pragma $library" cc -target "$target" named.c -o named
        links "$target -l$library" cc -target "$target" main.c "-l$library" -o named
    done
    echo 'double cos(double); volatile double angle; void _start(void) { angle = cos(angle); for (;;) {} }
#pragma comment(lib, "m")' > cosine.c
    links "$target pragma m and cos" cc -target "$target" -nostartfiles cosine.c -o cosine
    named_in_source m
    refuses "$target pragma m -nostdlib" 'dependent library specifier: m' cc -target "$target" -nostdlib named.c -o named
    for library in stdc++ missing; do
        named_in_source "$library"
        refuses "$target pragma $library" "dependent library specifier: $library" cc -target "$target" named.c -o named
    done
    mkdir own
    "$tonic" cc -target "$target" -c helper.c -o helper.o
    "$tonic" ar rcs own/libm.a helper.o
    { echo '#pragma comment(lib, "m")'; cat use_helper.c; } > named.c
    links "$target pragma m and a library of the user" cc -target "$target" named.c -Lown -o named
}
libraries_of_machine() {
    target=$1
    "$tonic" cc -target "$target" -c helper.c -o helper.o
    mkdir -p own moved/lib
    for library in m planted; do "$tonic" ar rcs "own/lib$library.a" helper.o; done
    ln "$tonic" moved/ 2> /dev/null || cp "$tonic" moved/
    ln -s "$(dirname "$tonic")/lib/"* moved/lib/
    for directory in lib lib64 usr/lib usr/lib64 "usr/lib/${target%%-*}-linux-gnu"; do
        mkdir -p "moved/lib/$directory"
        cp own/* "moved/lib/$directory/"
    done
    installed=$tonic
    tonic=$PWD/moved/$(basename "$tonic")
    for library in m planted; do
        { echo "#pragma comment(lib, \"$library\")"; cat use_helper.c; } > named.c
        links "$target pragma $library in a folder of the user" cc -target "$target" named.c -Lmoved/lib/usr/lib -o named
        refuses "$target pragma $library in a folder of the machine" "helper\|specifier: $library" cc -target "$target" named.c -o named
    done
    tonic=$installed
}
temporary_folder() {
    links "$1 object" cc -target "$1" -c main.c -o main.o
    links "$1" cc -target "$1" main.o -o main
    export TMPDIR="$work/missing" TMP="$work/missing" TEMP="$work/missing"
    links "$1 without a temporary folder" cc -target "$1" main.o -o main
}
other_names() {
    names_file 'the host -print-file-name=libc++.modules.json' -print-file-name=libc++.modules.json
    for target in wasm32-freestanding x86_64-linux-none; do
        names "$target -print-file-name=libc++.modules.json" -target "$target" -print-file-name=libc++.modules.json
        [ "$named" = libc++.modules.json ] || fail "$target -print-file-name=libc++.modules.json names $named"
    done
    mkdir -p moved/lib
    ln "$tonic" moved/ 2> /dev/null || cp "$tonic" moved/
    cp -R "$(dirname "$tonic")/lib/libcxx" moved/lib/libcxx
    "moved/$(basename "$tonic")" c++ -target x86_64-linux-musl -print-file-name=libc++.modules.json > named 2> log || fail "the moved compiler: $(head -n 3 log)"
    named=$(tr -d '\r' < named)
    case $(printf %s "$named" | tr '\\' /) in
    *moved/lib/libcxx/libc++.modules.json) [ -f "$named" ] || fail "the moved compiler names $named" ;;
    *) fail "the moved compiler names $named" ;;
    esac

    mkdir -p named_root/lib
    echo '!<arch>' > named_root/lib/libc.a
    cp named_root/lib/libc.a named_root/lib/libws2_32.a
    for option in -Bnamed_root/lib --sysroot=named_root; do
        for case in x86_64-linux-musl:libc.a x86_64-windows-gnu:libws2_32.a; do
            names "${case%:*} $option" -target "${case%:*}" "$option" "-print-file-name=${case#*:}"
            [ "$(printf %s "$named" | tr '\\' /)" = "named_root/lib/${case#*:}" ] || fail "${case%:*} $option -print-file-name=${case#*:} names $named"
        done
    done
}

import_library_alone() {
    export TONIC_GLOBAL_CACHE_DIR="$work/alone"
    names_file 'ws2_32 alone' -target x86_64-windows-gnu -print-file-name=libws2_32.a
    set -- alone/o/*
    [ $# -eq 1 ] || fail "-print-file-name=libws2_32.a builds $# pieces"
    rm -rf alone/o
    names_file 'ws2_32 again' -target x86_64-windows-gnu -print-file-name=libws2_32.a
}

check_row() {
    work=$output/$(printf '%s-' "$@")
    mkdir "$work"
    cp "$sources"/* "$work/"
    cd "$work"
    "$@"
    [ "$failures" -eq 0 ]
}
check() { row check_row "$@"; }

begin_rows "$output/rows"
for arch in x86_64 aarch64; do
    for target in "$arch-linux-musl" "$arch-linux-gnu"; do check without_libraries "$target" "$arch"; done
done
for arch in x86_64 aarch64; do
    for case in linux-musl:util linux-gnu:util macos:info macos:poll windows-gnu:bits; do check own_library "$arch-${case%:*}" "${case#*:}"; done
    for target in "$arch-linux-musl" "$arch-linux-gnu"; do check relocatable "$target" "$arch"; done
    check without_libc "$arch"
    check static_libc "$arch"
    check shared_library "$arch"
    check windows_and_macos "$arch"
done
for target in x86_64-linux-musl aarch64-linux-gnu; do check distributed "$target"; done
for target in x86_64-linux-musl aarch64-linux-gnu x86_64-windows-gnu aarch64-macos wasm32-freestanding wasm64-freestanding; do check searches "$target"; done
for target in x86_64-linux-musl aarch64-linux-gnu x86_64-windows-gnu aarch64-macos wasm32-freestanding; do check dry_run "$target"; done
for target in x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-windows-gnu aarch64-windows-gnu aarch64-macos; do check verbose_libraries "$target"; done
for target in x86_64-linux-gnu aarch64-linux-gnu; do check verbose_libraries "$target" -static-libgcc; done
for target in x86_64-linux-gnu aarch64-linux-musl x86_64-windows-gnu aarch64-macos; do check own_folder "$target"; done
for target in wasm32-freestanding wasm64-freestanding; do check optimizer "$target"; done
for target in x86_64-linux-gnu aarch64-linux-gnu x86_64-linux-musl aarch64-linux-musl x86_64-windows-gnu aarch64-windows-gnu aarch64-macos; do check unwinder_and_openmp "$target"; done
for arch in x86_64 aarch64; do
    for target in "$arch-linux-musl" "$arch-linux-gnu" "$arch-macos" "$arch-windows-gnu"; do check file_names "$target"; done
    check named_files "$arch"
done
for target in x86_64-linux-musl aarch64-linux-musl; do check libraries_in_source "$target" c m rt pthread util resolv dl crypt xnet; done
for target in x86_64-linux-gnu x86_64-linux-gnu.2.28 aarch64-linux-gnu; do check libraries_in_source "$target" c m rt pthread util resolv dl; done
if [ "$host_os" != windows ]; then
    for target in x86_64-linux-musl aarch64-linux-gnu; do check libraries_of_machine "$target"; done
fi
for target in x86_64-linux-musl x86_64-linux-gnu aarch64-macos x86_64-windows-gnu; do check temporary_folder "$target"; done
for target in x86_64-linux-gnu aarch64-linux-gnu; do check unwinder_needed "$target"; done
check other_names
check import_library_alone
run_rows

if [ "$failures" -ne 0 ] || [ "$rows_failed" -ne 0 ]; then
    echo "link defaults: $rows_failed of $row_count rows failed" >&2
    exit 1
fi
echo "link defaults passed"
