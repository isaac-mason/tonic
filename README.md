# tonic

One download that compiles and links C and C++ for any system, from any system, built on clang, lld and LLVM at a pinned version.
The same tonic gives the same program on every machine, and uses nothing from the machine it runs on.

## Using

Unpack a release and put its folder on `PATH`. It needs macOS 15, Windows 10 or later, or any Linux.

    tonic cc -target aarch64-macos hello.c -o hello
    tonic c++ -target x86_64-windows-gnu app.cpp -o app.exe
    tonic ld.lld | ld64.lld | lld-link | wasm-ld
    tonic clang-scan-deps -format=p1689 -- tonic c++ -target aarch64-macos -std=c++20 -c app.cpp -o app.o
    tonic ar | ranlib | dlltool | lib | objcopy | strip | install_name_tool | rc

C++ programs for glibc Linux, which is what `-target x86_64-linux-gnu` and a build on an ordinary Linux machine make, need
the system's `libgcc_s.so.1`, as with GCC and Clang. Desktop and server systems have it. A minimal container may not, and the
program then stops at once with

    error while loading shared libraries: libgcc_s.so.1: cannot open shared object file: No such file or directory

Install the system's `libgcc` package (`libgcc-s1` on Debian and Ubuntu), or build for `x86_64-linux-musl`, which needs nothing
from the system. `-static-libgcc` also removes the need, but such a program can crash when a thread ends through
`pthread_exit` or `pthread_cancel`.

Targets are `<arch>-<os>[-<abi>]`: `x86_64-linux-musl`, `aarch64-linux-gnu`, `x86_64-macos`, `aarch64-windows-gnu`,
`wasm32-freestanding`, `wasm64-freestanding` and the other x86_64 and aarch64 combinations. `tests/targets.txt` lists the
other CPUs for Linux and the targets for FreeBSD, NetBSD and OpenBSD, with what each is tested on; `no-link` and `no-compile`
mark those that LLVM or LLD cannot build yet. An unsupported target is refused.
Without `-target`, tonic builds for the host. A version, as in `x86_64-linux-gnu.2.17` or `aarch64-macos.13.0`, is the oldest
system the program runs on; without one it is glibc 2.31 or macOS 15.0. Linux CPUs whose `time_t` was 32 bits, and
`powerpc64le`, start at a later glibc. A C++ program needs glibc 2.16 or newer.

`aarch64-linux-android` and `x86_64-linux-android` are for Android 10, which is API level 29, and later; `aarch64-linux-android.33`
starts at level 33. No NDK is needed. C++ programs hold their own copy of libc++.

`aarch64-ios` is for iPhones and iPads from iOS 17.4, `aarch64-ios.18.0` from 18.0, and `aarch64-ios-simulator` is for the simulator
on arm64 Macs. C and C++ need no SDK. A program that uses Apple's frameworks needs `-isysroot` with the folder of an iPhone SDK.

`-mcpu` and `-march` choose the CPU of your own code. The C and C++ libraries are always built for the oldest CPU of the
target, so an older one than that, as in `-target x86-linux-musl -march=i486`, does not work.

Runtime libraries are built on first use, which can take a minute or two, and cached; `TONIC_GLOBAL_CACHE_DIR` chooses where.

C++ exceptions and `dynamic_cast` do not work reliably between shared libraries, because each one contains its own copy of
libc++. `-shared-libstdc++`, given to every link, makes them use one copy that ships beside the program:

    tonic c++ -shared-libstdc++ app.cpp -o app
    cp "$(tonic c++ -print-file-name=libc++_shared.so)" .
    cp "$(tonic c++ -print-file-name=libunwind.so.1)" .    # musl and the BSDs only

For Windows the two files are `libc++.dll` and `libunwind.dll`, for macOS and iPhones the one is `libc++_shared.dylib`. This does not work
with `-static` or `-fsanitize=thread`. A C program that is linked to such a library takes the same unwinder with
`-shared-libgcc`.

## CMake

    cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<tonic>/cmake/tonic.cmake -DTONIC_TARGET=<target>

`<tonic>` is the unpacked folder. `TONIC_TARGET` defaults to the host.

For Android, `ANDROID_PLATFORM=android-33` also chooses the level, and `ANDROID_STL=c++_shared` the shared libc++. iPhone targets
use the SDK of the installed Xcode, or the one whose folder `CMAKE_OSX_SYSROOT` names.

Gradle builds with tonic when `externalNativeBuild.cmake` in `build.gradle` has `version '3.31.5'`, or any other from 3.24, and `defaultConfig`
passes it `arguments '-DCMAKE_TOOLCHAIN_FILE=<tonic>/cmake/tonic.cmake'`. Gradle still wants an NDK installed. Leave `ANDROID_STL` alone there,
since for `c++_shared` Gradle packs the NDK's older libc++ into the app.

Set `PKG_CONFIG_LIBDIR` to the target's `pkgconfig` folder for anything that calls `pkg-config` outside CMake's configure step,
or it offers this machine's libraries.

## Building from source

    ./bootstrap
    ./cross <target>

`./bootstrap` builds `build/stage1/out/tonic` with the system compiler. `./cross <target>` uses it to build tonic for
another host.

## Updating

`pins` lists every upstream input. `./update <component> [version]` moves one to a new version, and `./update --check`
regenerates them all and compares with the committed files. See `tools/README.md`.

## License

Apache-2.0 with LLVM exceptions.
