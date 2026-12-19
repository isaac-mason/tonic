# tonic

A self-contained C and C++ toolchain: one download, any host builds for any target, with the same bytes out on every host.

## Building

    ./bootstrap

The script fetches the pinned LLVM commit into `llvm-project/`, builds clang and lld as static libraries with the system compiler, and links them into a single `tonic` executable at `build/stage1/out/bin/tonic`. The builtin C headers are installed beside it in `build/stage1/out/lib/include`.

## Using

    tonic cc -target x86_64-linux-none -c program.c
    tonic cc -target aarch64-macos program.c -o program
    tonic ld.lld | ld64.lld | lld-link | wasm-ld
    tonic ar | ranlib

Targets are written as `<arch>-<os>[-<abi>]`: `x86_64-linux-none`, `aarch64-linux-none`, `x86_64-macos`, `aarch64-macos`, `x86_64-windows-gnu`, `aarch64-windows-gnu`, `wasm32-freestanding` and `wasm64-freestanding`.

## Updating

`pins` lists every upstream input. `./update <component> [version]` moves one of LLVM, glibc, musl, mingw or linux to a new version and `./update --check` regenerates them all from `pins` and compares with the committed data; see `tools/README.md`.

## Testing

    tests/determinism.sh build/stage1/out/bin/tonic

prints the digest of each target's object and linked output; the digests are the same on every host.

## License

Apache-2.0 with LLVM exceptions.
