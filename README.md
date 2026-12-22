# tonic

A C and C++ toolchain in one executable, built on clang, lld and LLVM at a pinned version.

## Using

    tonic cc -target aarch64-macos hello.c -o hello
    tonic c++ -target x86_64-windows-gnu app.cpp -o app.exe
    tonic ld.lld | ld64.lld | lld-link | wasm-ld
    tonic clang-scan-deps -format=p1689 -- tonic c++ -target aarch64-macos -std=c++20 -c app.cpp -o app.o
    tonic ar | ranlib | dlltool | lib | objcopy | rc

Targets are `<arch>-<os>[-<abi>]`: `x86_64-linux-musl`, `aarch64-linux-gnu`, `x86_64-macos`, `aarch64-windows-gnu`,
`wasm32-freestanding`, `wasm64-freestanding` and the other x86_64 and aarch64 combinations. An unsupported target is refused.
Without `-target`, tonic builds for the host. Runtime libraries are built on first use and cached;
`TONIC_GLOBAL_CACHE_DIR` chooses where.

C++ exceptions and `dynamic_cast` do not work reliably between shared libraries, because each one contains its own copy of
libc++.

## CMake

    cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<tonic>/cmake/tonic.cmake -DTONIC_TARGET=<target>

`TONIC_TARGET` defaults to the host.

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
