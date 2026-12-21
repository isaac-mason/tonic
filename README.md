# tonic

A C and C++ toolchain in one executable, built on clang, lld and LLVM at a pinned version.

## Using

    tonic cc -target aarch64-macos hello.c -o hello
    tonic c++ -target x86_64-windows-gnu app.cpp -o app.exe
    tonic ld.lld | ld64.lld | lld-link | wasm-ld
    tonic ar | ranlib | dlltool | lib | objcopy | rc

Targets are `<arch>-<os>[-<abi>]`: `x86_64-linux-musl`, `aarch64-linux-gnu`, `x86_64-macos`, `aarch64-windows-gnu`,
`wasm32-freestanding` and the other x86_64, aarch64 and wasm combinations of those systems. `tonic cc -target <target> --version`
shows how a target is read; an unsupported one is refused.

## CMake

    cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<tonic>/cmake/tonic.cmake -DTONIC_TARGET=<target>

`TONIC_TARGET` defaults to the host.

## Building from source

    ./bootstrap
    ./cross <host>

`./bootstrap` builds `build/stage1/out/tonic` with the system compiler. `./cross <target>` uses it to build tonic for
another host.

## Updating

`pins` lists every upstream input. `./update <component> [version]` moves one to a new version, and `./update --check`
regenerates them all and compares with the committed files. See `tools/README.md`.

## License

Apache-2.0 with LLVM exceptions.
