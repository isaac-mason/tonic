# tonic

A self-contained C and C++ toolchain: one download, any host builds for any target, with the same bytes out on every host.

## Building

    ./bootstrap

The script fetches the pinned LLVM commit into `llvm-project/`, builds clang and lld as static libraries with the system compiler, and links them into a single `tonic` executable at `build/stage1/out/tonic`. The builtin C headers are installed beside it in `build/stage1/out/lib/include`.

Then `./cross <target>` builds tonic itself for another host with that `tonic`: it builds zlib and zstd, then LLVM, clang and lld, then `tonic`, for the target, strips the executable at link time and installs the result under `build/cross/<target>/out`. Hosts are `x86_64|aarch64-linux-musl`, `x86_64|aarch64-linux-gnu`, `x86_64|aarch64-macos` and `x86_64|aarch64-windows-gnu`.

In `./cross`, Ninja chooses the number of parallel CMake build jobs by default. Set `CMAKE_BUILD_PARALLEL_LEVEL` to limit it, or `TONIC_JOBS` to set the job count for both `./bootstrap` and `./cross`.

## Using

`tonic --version`, `tonic cc --version` and `tonic c++ --version` print the pinned Clang version, host target, thread model and installation directory. To inspect a different target, use `tonic cc -target <target> --version`.

    tonic cc -target x86_64-linux-none -c program.c
    tonic cc -target aarch64-macos program.c -o program
    tonic ld.lld | ld64.lld | lld-link | wasm-ld
    tonic ar | ranlib

Targets are written as `<arch>-<os>[-<abi>]`: `x86_64-linux-none`, `aarch64-linux-none`, `x86_64-macos`, `aarch64-macos`, `x86_64-windows-gnu`, `aarch64-windows-gnu`, `wasm32-freestanding` and `wasm64-freestanding`. A macOS target takes the minimum system version after the name, `aarch64-macos.11.0`, and optionally a maximum, `aarch64-macos.11.0...14.2`; the default minimum is 15.0.

## CMake

    cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<tonic>/cmake/tonic.cmake [-DTONIC_TARGET=<arch>-<os>[-<abi>]]

`cmake/tonic.cmake` points CMake's C, C++ and assembler compilers, `ar` and `ranlib` at `tonic` (`TONIC_EXECUTABLE` overrides the `tonic` in the folder above `cmake/`) and builds for `TONIC_TARGET`, which defaults to the host. A target other than the host's makes CMake cross-compile.

## Releasing

    TONIC_INSTRUMENT=1 ./cross <target>
    tools/train.sh
    ./cross <target>

The `profile` workflow builds an instrumented compiler with tonic on each release target. On macOS and Linux it follows Clang’s `clang/cmake/caches/Release.cmake` at the LLVM pin. Both stages use ThinLTO. The instrumented compiler runs the pinned `clang/utils/perf-training` workload, including both C++ frontend invocations and a Release build of LLVMSupport. On Windows the workload follows `llvm/utils/release/build_llvm_release.bat`. It drops CMake probe profiles and builds the `Sema.cpp` object without ThinLTO. Both recipes use IR instrumentation and merge the results with the pinned `llvm-profdata`.

LLVM uses the source filename in the profile key for local functions. Both profile generation and use pass [LLVM’s directory prefix count](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/llvm/lib/ProfileData/InstrProf.cpp#L65-L81) for the current checkout. This keeps paths like `llvm-project/lld/ELF/InputSection.cpp` distinct from `llvm-project/lld/MachO/InputSection.cpp` across different checkout locations. Training checks the merged profile for repository-relative keys.

Keep each generated `build/profiles/<target>.tar.xz` with its `<target>.txt` provenance in `profiles/`. The final cross build checks the LLVM revision, target and SHA-256 before using the same merged profile on every builder. Targets without a pinned profile use the uninstrumented bootstrap configuration. Set `TONIC_PROFDATA` to a merged profile path to test a replacement locally.

    ./package <host> <version> [directory]

packs the stage 2 build of one host (`build/cross/<target>/out`, or `directory`) into `build/package/tonic-<host>-<version>.tar.xz`, a `.zip` for Windows, beside a `.sha256` file in `sha256sum`'s form. Hosts are `aarch64-macos`, `x86_64-macos`, `aarch64-linux`, `x86_64-linux`, `aarch64-windows` and `x86_64-windows`. The archive holds one folder, `tonic-<host>-<version>/`, with `tonic` (`tonic.exe` on Windows) and `lib/` beside it, as in Zig's release archives, and `cmake/tonic.cmake`, `README.md`, `LICENSE` and `NOTICES`; entries are sorted, owned by root and dated 1980-01-01, so the same input gives the same bytes.

## Updating

`pins` lists every upstream input. `./update <component> [version]` moves one of LLVM, glibc, musl, mingw, linux, zlib or zstd to a new version and `./update --check` regenerates them all from `pins` and compares with the committed data, reproducing the Linux kernel headers with `make headers_install` on Linux and verifying the committed headers against a pinned digest on macOS and Windows; see `tools/README.md`.

### Patch origins and build workarounds

Paths are relative to [`patches/`](patches). The [update guide](tools/README.md) describes how to refresh the libc sources and compare the runtime changes with Zig.

| Patch | Origin | Purpose |
| --- | --- | --- |
| [`clang-no-libclang-cpp.patch`](patches/clang-no-libclang-cpp.patch) | Port from zig-bootstrap | Skip the shared Clang library when linking Clang statically into the driver. |
| [`clang-no-offload-arch-symlinks.patch`](patches/clang-no-offload-arch-symlinks.patch) | Port from zig-bootstrap | Avoid installing aliases for the unused standalone offload tool. |
| [`clang-ubsan-debug-prefix-map.patch`](patches/clang-ubsan-debug-prefix-map.patch) | Tonic | Apply the debug prefix map to UBSan source locations so they respect the requested path mapping. |
| [`cross/llvm-build-static-keeps-link-mode.patch`](patches/cross/llvm-build-static-keeps-link-mode.patch) | Tonic | Build static LLVM libraries while leaving executable linkage to the target driver. |
| [`libc/glibc.patch`](patches/libc/glibc.patch) | Local import from Zig | Keep older glibc stat aliases, x86 time types and kernel feature checks usable across target versions. |
| [`libc/mingw.patch`](patches/libc/mingw.patch) | Local import from Zig | Preserve MinGW startup, exception handling and import library changes when refreshing mingw-w64. |
| [`libc/musl.patch`](patches/libc/musl.patch) | Upstream musl backports and Zig changes | Carry [post-release fixes and target ABI changes](tools/README.md#refreshing-the-musl-sources) in the pinned release. |
| [`lld-macho-stable-unwind.patch`](patches/lld-macho-stable-unwind.patch) | Partial backport of [LLVM PR #252999](https://github.com/llvm/llvm-project/pull/252999/commits/5494637f3a87e3ba183476661b3ed424d0b96716) with a Tonic addition | Sort equal Mach-O addresses by encoding and range length. The final input file ID key keeps distinct exception data in the same order across thread counts. |
| [`lld-respect-build-tools.patch`](patches/lld-respect-build-tools.patch) | Port from zig-bootstrap | Honor `LLD_BUILD_TOOLS=OFF` when building only the linker libraries. |
| [`lld-skip-docs.patch`](patches/lld-skip-docs.patch) | Port from zig-bootstrap | Leave LLD documentation targets out of the bootstrap. |
| [`llvm-tablegen-stable-order.patch`](patches/llvm-tablegen-stable-order.patch) | Tonic | Retain insertion order for equally frequent matcher types and tied calling convention predicates across build hosts. |
| [`runtimes/libcxx-assertion-handler.patch`](patches/runtimes/libcxx-assertion-handler.patch) | Port from Zig | Supply the default libc++ assertion handler without an installed CMake configuration. |
| [`runtimes/libcxx-no-config-site.patch`](patches/runtimes/libcxx-no-config-site.patch) | Port from Zig | Configure libc++ through target defines without a generated `__config_site`. |
| [`runtimes/libcxx-tzdb-abort.patch`](patches/runtimes/libcxx-tzdb-abort.patch) | Port from Zig | Compile the time zone database fallback on targets without a database path. It aborts if called. |
| [`runtimes/libcxxabi-respect-ndebug.patch`](patches/runtimes/libcxxabi-respect-ndebug.patch) | Port from Zig | Disable libc++abi assertions in builds with `NDEBUG`. |
| [`runtimes/ubsan-halt-on-error.patch`](patches/runtimes/ubsan-halt-on-error.patch) | Tonic | Match Zig's default of stopping on the first UBSan error. |

Linux builds of the compiler link [mimalloc 3.7.2 using its static override](https://github.com/microsoft/mimalloc/blob/d152301e379fd5040408a9a1f60b4b0db9811ab4/readme.md#L569-L584). `./cross` checks the source archive against `pins`, builds `src/static.c` with tonic and links the resulting object before the static libraries. Programs compiled by tonic keep their target allocator.

The macOS driver passes [LLVM’s `-rdynamic`](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/llvm/cmake/modules/AddLLVM.cmake#L1538-L1557) alongside `-dead_strip`. [Clang translates it to `-export_dynamic`](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/clang/lib/Driver/ToolChains/Darwin.cpp#L243-L245) so the linker retains symbols used by frontend plugins. Both native macOS release builds run a plugin against the linked compiler.

On Windows ARM64, [LLVM’s release workflow](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/.github/workflows/release-binaries.yml#L342-L351) passes the runner architecture to [Visual Studio](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/llvm/utils/release/build_llvm_release.bat#L295-L301). Native `Hostarm64/arm64/cl.exe` 19.52 ran out of heap compiling `AMDGPUInstPrinter.cpp` at `/O2 /Ob2` with [four jobs](https://github.com/isaac-mason/tonic/actions/runs/50638267378/job/156252350778) and [one job](https://github.com/isaac-mason/tonic/actions/runs/50642225372/job/156264767025). Both hit C1002 in pass 2 at `AMDGPUGenAsmWriter.inc:116973`. [Disabling optimization for this file](https://github.com/isaac-mason/tonic/actions/runs/50641918987/job/156263806525) failed at the same line.

The native LLVM helpers use the pinned ARM64 release’s `clang-cl` and `lld-link`, following [LLVM’s Windows release script](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/llvm/utils/release/build_llvm_release.bat#L193-L208). [All 1,593 helper build steps](https://github.com/isaac-mason/tonic/actions/runs/50643790151/job/156273539134) completed at full optimization with four jobs. Tonic compiles the instrumented and release stages.

The Windows compiler reserves [LLVM’s 16 MiB MinGW stack](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/llvm/cmake/modules/HandleLLVMOptions.cmake#L572-L581). At the linker’s default 1 MiB, the instrumented build overflowed the compiler stack in `CSKYTargetParser.cpp` on x64 and in `Dwarf.cpp` and `ELF.cpp` on ARM64. The frontend test checks that [deep template instantiation](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/clang/test/SemaTemplate/instantiation-depth-default.cpp) reaches Clang’s diagnostic.

Git Bash can pass an 8.3 alias such as `RUNNER~1` for a directory that Windows reports by its long name. The driver [expands short names as LLVM does](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/llvm/lib/DTLTO/DTLTOInputFiles.cpp#L53-L68) to recognize aliases of the working directory. Both spellings get the same default debug prefix map. Explicit maps still take precedence.

## Testing

    tests/determinism.sh build/stage1/out/tonic

prints the digest of each target's object and linked output; the digests are the same on every host.

    tests/real/run.sh build/stage1/out/tonic [output]

builds zstd, SQLite and Box2D for every target with `tonic cc` and runs each project's own tests where the target can run: on the host's own operating system and architecture, x86_64 under emulation on an aarch64 macOS or Windows host, and the Linux targets in Docker on a macOS host (or anywhere with `TONIC_DOCKER=1`; `ubuntu:24.04` for glibc and `alpine:3.20` for musl, `TONIC_IMAGE` and `TONIC_MUSL_IMAGE` name other images). Targets the host cannot run are built only. `TONIC_REAL_PROJECTS`, `TONIC_REAL_TARGETS` and `TONIC_REAL_SECONDS` narrow the run.

    tests/ubsan.sh build/stage1/out/tonic [output]

builds a C and a C++ program with `-fsanitize=undefined` for every target and runs them where the target can run, as `tests/real/run.sh` does, and prints the digest of each executable, which does not depend on the host that built it: each must print the runtime's report, exit with a failure and not reach the code after the undefined behaviour. `TONIC_UBSAN_TARGETS` narrows the run.

    tests/asan.sh build/stage1/out/tonic [output]
    tests/tsan.sh build/stage1/out/tonic [output]

build a C and a C++ program with `-fsanitize=address` (a heap use after free) or `-fsanitize=thread` (a data race) for each supported target and run them the same way, each printing the runtime's report; `TONIC_ASAN_TARGETS` and `TONIC_TSAN_TARGETS` narrow the run. TSan on x86_64 Linux cannot run under emulation (it needs the kernel's address space layout), so that target is built only on a host that is not x86_64 Linux. Windows ASan supports only the x86_64 target. The test copies `libclang_rt.asan_dynamic-x86_64.dll` beside the program and checks that `aarch64-windows-gnu` accepts compile-only instrumentation and dry runs, then rejects a link that needs the missing ASan runtime.

    tests/bar.sh <tonic> <clang> <release archive> <work directory> <results directory>
    tests/bar.sh --summary <directory of results-*> [build run JSON]

The `identity` workflow builds the pinned TableGen tools natively on each of the six hosts. Each host uses its own tonic from a `stage1` run to cross-compile the same `x86_64-linux-musl` executable. All six SHA-256 digests must agree. The comparison publishes the digests, elapsed seconds and job counts as the `stage2` artifact. It runs alongside the host tests after `stage1` builds the compilers.

CI installs tonic under `/opt/tonic` for sanitizer identity checks. Clang embeds both `@executable_path` and the absolute runtime directory in Mach-O programs. Windows resolves the install path as `D:/opt/tonic` through [GetModuleFileNameW](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/llvm/lib/Support/Windows/Path.inc#L207-L237). The comparison reports these byte differences as failures.

The `stage2` workflow takes a `stage1` run ID and builds a profiled release compiler on each native host. It reuses the native x86_64 Linux build from `identity` and requires the matching profile for every compiler.

The `bar` workflow packages the six hosts at the revision of the selected `stage2` run. R4 times the compiler extracted from each release archive. R5 measures that archive and its installed tree. The scoreboard compares the compiler and archive SHA-256 digests with `tonic-<host>.build.json` beside the archive and checks the host, workflow, run ID and commit. It labels results from a `stage1` run as diagnostics and fails the release checks. The native stage 2 builds use `./cross` with unused sections removed and symbols stripped. Linux links musl statically.

The optional `compare-link` input to `stage2` runs `tests/release-link.sh` after uploading each native compiler. It relinks the same object files without stripping or dead section removal, reports the executable sizes and compares the program and UBSan digests. To reproduce locally, run `TONIC_KEEP_BUILD=1 ./cross <native target>` followed by `tests/release-link.sh`. The release stays in `out` and the control build in `tonic-build`.

CI publishes one table and the raw results. Both Macs use the unmodified LLVM pin built by `clang` with `clang/cmake/caches/Release.cmake` (ThinLTO and IR PGO). The `clang-windows` workflow takes the Windows x64 bootstrap, flags and Sema.cpp training from the pinned `llvm/utils/release/build_llvm_release.bat` (IR PGO without ThinLTO). The Linux hosts and aarch64 Windows use the matching binaries published by LLVM.

Both compilers get the same sources, target, library headers and project options. Upstream Clang applies its own code generation and preprocessor defaults. The comparison alternates the order per file and trial, checks the bytes of each object on every trial and reports median times across three trials. For `--version`, the scoreboard warms up each executable once, alternates which runs first and reports both medians over 31 launches each. On each host, tonic’s median startup time must be no greater than upstream Clang’s. The [object comparison](tests/bar/objects.md) records the causes of the original differences and how to reproduce them. The scoreboard prints the measurements and fails for unmet limits, missing coverage or differing hashes. `python3 -B tests/bar/test_scoreboard.py` exercises the command with a complete result set and independent corruptions.

`tests/bar/targets.txt` records the libc targets and glibc minimums from Zig's `std.zig.target.available_libcs` and the freestanding architectures from `hasLlvmSupport` at `9e21007069c1ec4f42d50cd220f72c43be411601`, plus `wasm32-wasi-musl` from Zig 0.14.1. The scoreboard reads glibc versions from `lib/libc/glibc/abilists`. It checks linked programs for hosted targets, C and C++ objects for freestanding targets and linked WebAssembly programs on Node 24. The tool probes exercise a command on actual input. The cache probe links a C++ program twice and counts the target files created on the first build and left unchanged on the second.

## License

Apache-2.0 with LLVM exceptions.
