# Sysroot update tools

These regenerate the data under `lib/libc`. They are built with `cmake -DTONIC_BUILD_TOOLS=ON` and need only a C++17 compiler.

| Tool | Input | Writes |
|---|---|---|
| `update_glibc <glibc source> <tonic>` | a glibc source tree | `lib/libc/glibc` |
| `update_mingw <tonic> <mingw-w64 source>` | a mingw-w64 source tree | `lib/libc/mingw`, including `merged-import-libs.txt` |
| `update_linux_headers --search-path <dir> --out <dir>` | `make headers_install` output per architecture, as `<dir>/<arch>/include` | `any-linux-any` and one `<arch>-linux-any` per architecture, to copy into `lib/libc/include` |
| `extract_pkg <package> <directory> <path> [--only <path>]...` | a macOS installer package: xar, then pbzx, then cpio, on every host | the files below `<path>` of its payload |
| `fetch_macos_headers --include <SDK>/usr/include --out <directory> <depfile>...` | the dependency files of preprocessing `macos-headers.c` for each architecture | the SDK headers they list, united, which is `lib/libc/include/any-darwin-any` |
| `gen_macos_headers_source <SDK>/usr/include` | an SDK header directory | a list of every header, as a starting point for `macos-headers.c` |
| `process_headers --abi <glibc\|musl> --search-path <dir> --out <dir>` | one install per target as `<dir>/<triple>/usr/include` (glibc) or `<dir>/<arch>/usr/local/musl/include` (musl) | `generic-<abi>` and one `<arch>-linux-<abi>` per target, to copy into `lib/libc/include` |
| `gen_stubs <dir>` | `<dir>/<arch>/lib/libc.so` from a musl build per architecture | `libc.S` on standard output, to copy to `lib/libc/musl/libc.S` |
| `build_pieces` | a built `tonic` and the data under `lib/libc` | the prebuilt pieces of one target (see below) |

`lib/libc/darwin/libSystem.tbd` is the SDK's `usr/lib/libSystem.B.tbd`. `extract_pkg` follows c3c's SDK fetcher (`src/utils/xar.c`, `pbzx.c`, `cpio.c`, `fetch_sdk/macos_sdk.c`), with `vendor/xz` (xz-embedded, as c3c's `dependencies/xz`) for pbzx's xz chunks and `vendor/puff` (zlib's `contrib/puff`) for the xar table of contents.

## Prebuilt pieces

`build_pieces --tonic <tonic> --repo <tonic repo> --llvm-source <llvm-project> --llvm-install <llvm install> --target <target> --out <lib directory> --scratch <directory>` compiles, with the given `tonic`, everything a link needs that is not generated at link time:

| Target | Pieces in `<out>/<target>` |
|---|---|
| `<arch>-linux-musl` | `crt1.o`, `rcrt1.o`, `Scrt1.o`, `libc.a`, `libc_pic.a`, `libc.so` (the stub that dynamic links read), `libc++.a`, `libc++abi.a`, `libunwind.a`, `libcompiler_rt.a`, `libclang_rt.ubsan_standalone.a`, `libclang_rt.ubsan_standalone_cxx.a`, `libclang_rt.asan.a`, `libclang_rt.asan_cxx.a`, `libclang_rt.asan_static.a`, `libclang_rt.tsan.a`, `libclang_rt.tsan_cxx.a` |
| `<arch>-linux-gnu` | `glibc-2.32`, `glibc-2.33` and `glibc-2.34` directories, each with `crt1.o`, `Scrt1.o` and `libc_nonshared.a` (the three differ in the files the glibc version changes), `libc++.a`, `libc++abi.a`, `libunwind.a`, `libcompiler_rt.a`, `libclang_rt.ubsan_standalone.a`, `libclang_rt.ubsan_standalone_cxx.a`, `libclang_rt.asan.a`, `libclang_rt.asan_cxx.a`, `libclang_rt.asan_static.a`, `libclang_rt.tsan.a`, `libclang_rt.tsan_cxx.a` |
| `<arch>-windows-gnu` | `crt2.o`, `dllcrt2.o`, `libmingw32.a`, `libc++.a`, `libc++abi.a`, `libunwind.a`, `libcompiler_rt.a`, `libclang_rt.ubsan_standalone.a`, `libclang_rt.ubsan_standalone_cxx.a` |
| `x86_64-windows-gnu` additionally | `libclang_rt.asan_dynamic-x86_64.dll`, `libclang_rt.asan_dynamic-x86_64.dll.a`, `libclang_rt.asan_dynamic_runtime_thunk-x86_64.a` |
| `<arch>-macos` | `libc++.a`, `libc++abi.a`, `libcompiler_rt.a`, `libclang_rt.ubsan_standalone.a`, `libclang_rt.ubsan_standalone_cxx.a`, `libclang_rt.asan_osx_dynamic.dylib`, `libclang_rt.tsan_osx_dynamic.dylib` |
| `<arch>-linux-none`, `wasm32-freestanding`, `wasm64-freestanding` | `libcompiler_rt.a` |

`libcompiler_rt.a` is LLVM's compiler-rt builtins, built from the pinned LLVM source through its own CMake files. `libunwind.a` is the pinned LLVM libunwind. `libc++.a` and `libc++abi.a` are the pinned LLVM libc++ and libc++abi, compiled position independent with the source lists, flags and defines of Zig's `src/libs/libcxx.zig` and no `__config_site`; `tonic c++` (and any link that names `-lc++`) puts `libc++abi.a`, `libc++.a` and, off macOS, `libunwind.a` before the libc. The headers are staged in `lib/libcxx/include` and `lib/libcxxabi/include`. The glibc shared-object stubs and the mingw-w64 import libraries are not pieces: every link generates them.

### UBSan runtime

`libclang_rt.ubsan_standalone.a` and `libclang_rt.ubsan_standalone_cxx.a` are the pinned compiler-rt's standalone UBSan runtime, compiled from `sanitizer-common-sources.txt`, `sanitizer-coverage-sources.txt`, `ubsan-sources.txt`, `ubsan-standalone-sources.txt` and `ubsan-cxx-sources.txt` (the sources the compiler-rt CMake lists build into `libclang_rt.ubsan_standalone`, without the other operating systems' files and the DLL thunks) with its flags. A link whose compilation needs the runtime (clang's `SanitizerArgs::needsUbsanRt` and `needsUbsanCXXRt`, so `-fsanitize=undefined` without `-fsanitize-trap` or the minimal runtime) takes the archives from the pieces, whole, in place of the resource-directory paths clang's driver puts in the link, and adds the libraries they call: `libunwind.a` on Linux, `libc++abi.a` on macOS for `__cxa_demangle`, and the `psapi`, `advapi32` and `synchronization` import libraries on Windows. The Windows compile passes `-fno-rtlib-defaultlib`, as Zig does for the same reason (`src/Compilation.zig:6644-6648`).

Tonic uses compiler-rt's UBSan runtime. The driver passes `-fno-sanitize-recover=all` whenever `-fsanitize=undefined` is enabled, before the user's arguments so an explicit `-fsanitize-recover=...` from the user still applies; every report therefore stops the program as Zig's runtime does (`lib/ubsan_rt.zig:152-176`, `:631-653`), and `UBSAN_OPTIONS` does not make it recover. UBSan source paths are embedded as the file name given, as Zig passes it (`src/main.zig:2003-2009`, `src/Compilation.zig:5616`); an absolute-path build embeds that path. compiler-rt's own `ubsan_minimal` runtime exports `__ubsan_handle_*_minimal` names, which is not what `-fsanitize=undefined` calls, and prints only the check's name and an address. The runtime is not built for `wasm32-freestanding`, `wasm64-freestanding` and `*-linux-none`, which compiler-rt's sanitizer_common does not support.

The headers `sanitizer_common` includes that the macOS set lacked (`asl.h`, `fstab.h`, `os/log.h`, `os/trace.h`, `os/trace_base.h`, `pthread/introspection.h`, `sys/timeb.h`, `sys/syscall.h`, `objc/objc-sync.h`, `util.h`, `utmp.h`) are listed in `tools/macos-headers.c`.

### ASan and TSan runtimes

TSan follows Zig's `src/libs/libtsan.zig`: its source lists for `tsan/rtl`, `sanitizer_common` and `interception` (`tsan-sources.txt`, with `tsan-linux-sources.txt` or `tsan-darwin-sources.txt` for the platform file), its flags (`-nostdinc++ -fvisibility=hidden -fvisibility-inlines-hidden -std=c++17 -fno-rtti -fno-exceptions -w`, `-fms-extensions` where the source needs it) and its assembly entry points (`tsan_rtl_amd64.S`, `tsan_rtl_aarch64.S`). On macOS it is a dynamic library named `libclang_rt.tsan_osx_dynamic.dylib` with install name `@rpath/libclang_rt.tsan_osx_dynamic.dylib`, header padding of 32, undefined symbols allowed and libc++ linked in, as Zig builds `clang_rt.tsan_osx_dynamic`; elsewhere it is a static archive. Zig queues it from `src/Compilation.zig:2476-2478` and links it with `must_link` because of its `.preinit_array`; here the link takes the archives whole, in place of the resource-directory paths clang's driver puts in the link, as for UBSan.

Two deliberate differences from Zig. Zig builds with `-DTSAN_CONTAINS_UBSAN=0`; here the runtime keeps compiler-rt's default of containing UBSan (the six `ubsan` sources, `ubsan-sources.txt`), because clang's `SanitizerArgs::needsUbsanRt` is false whenever TSan or ASan is on, on the assumption that they contain it, and a second runtime cannot be added beside them (both define `sanitizer_common`). The C++ operator `new` and `delete` replacements are in `libclang_rt.tsan_cxx.a`, linked only for C++, as compiler-rt splits them, where Zig puts `tsan_new_delete.cpp` in the main library.

ASan has no Zig precedent; the lists are compiler-rt's own (`asan/CMakeLists.txt`'s `ASAN_SOURCES`, `ASAN_CXX_SOURCES`, `ASAN_STATIC_SOURCES` and the `ASAN_PREINIT_SOURCES` file, `lsan` for the leak checker it includes, and `sanitizer_common`, `sanitizer_common`'s coverage files and the UBSan sources it contains). On Linux clang's driver links `libclang_rt.asan_static.a`, `libclang_rt.asan.a` and, for C++, `libclang_rt.asan_cxx.a`, each whole, and tonic does the same from the pieces; on macOS clang links only the dynamic library, as tonic does, with `-rpath` to the pieces directory.

compiler-rt does not support static executables for ASan and TSan (their interceptors need the dynamic loader's `dlsym`), so a link with `-fsanitize=address` or `-fsanitize=thread` for a musl target is dynamic, as `-dynamic` makes it, and runs where the musl loader (`/lib/ld-musl-<arch>.so.1`) is installed. The C++ and `sanitizer_common` sources include `CoreFoundation/CFBase.h` on macOS without using it, so the header set carries the SDK's CoreFoundation headers that it includes (`any-darwin-any/CoreFoundation`).

The pinned compiler-rt supports Windows ASan only on x86 and x86_64 (`cmake/Modules/AllSupportedArchDefs.cmake`). On `x86_64-windows-gnu` ASan is built as clang's MinGW driver links it (`MinGW.cpp`, the `needsAsanRt` blocks): `libclang_rt.asan_dynamic-x86_64.dll` with its import library `.dll.a` (the DLL holds the UBSan runtime too) and `libclang_rt.asan_dynamic_runtime_thunk-x86_64.a`, from compiler-rt's `AsanDynamicRuntimeThunk`, `UbsanRuntimeThunk` and `SanitizerRuntimeThunk` source lists (`asan-thunk-sources.txt`, `sanitizer-thunk-sources.txt`). A link puts the import library first, then the thunk archive whole after `--require-defined __asan_seh_interceptor`. The program needs `libclang_rt.asan_dynamic-x86_64.dll` at run time, as `lib/<target>/libclang_rt.asan_dynamic-x86_64.dll` in the pieces; a link does not copy it, so it goes beside the executable or on `PATH`.

Not built, and why: Windows TSan (compiler-rt has none), TSan on `*-linux-*` other than x86_64 and aarch64 and 32-bit targets (compiler-rt supports 64-bit only), the `*-linux-none` and wasm targets (no sanitizer_common support), the minimal and static-link variants, and the other sanitizers (memory, hwaddress, leak alone, safestack, dataflow).

### libc++ notes

The libc++ files Zig edits in its copy (`lib/libcxx`, `lib/libcxxabi`) were compared with the pinned LLVM source. Tonic carries no patches; the edits that matter are given as compile flags and defines:

| Zig edit | Where in Zig | Here |
|---|---|---|
| `__config_site` dropped, its settings given as `-D` flags | `lib/libcxx/include/__config:13`, `__configuration/*.h:12-13` | `bootstrap` generates `__config_site` from upstream's `.in`; defines in `cxxDefines` |
| `tzdb.cpp` aborts where the upstream has an `#error` | `lib/libcxx/src/experimental/tzdb.cpp:61` | `experimental/tzdb.cpp` is not in `libcxx-sources.txt` |
| `_LIBCXXABI_ASSERT` respects `NDEBUG` | `lib/libcxxabi/src/abort_message.h:18` | `-D_LIBCXXABI_ASSERT(expr,msg)=((void)0)` on the libc++abi compile line in `build_pieces.cpp` |
| `__assertion_handler`, the default handler | `lib/libcxx/include/__assertion_handler` | `bootstrap` copies upstream's `default_assertion_handler.in` to `__assertion_handler` |

Edits not ported: the aligned-allocation define that the compiler sets in some cases (`__config:178`), which tonic leaves to the pinned header, and the Haiku and Serenity support (`__config:241`, `:242`, `:320`, `__locale:457` with the `__locale_dir` files, `cxxabi.h:182-183`, `cxa_thread_atexit.cpp:109-110`, `config_elast.h:36`), since tonic has no such targets. Other differences from Zig: one `-fPIC` archive instead of a pic and a non-pic pair, `-O3`, the hardening mode fixed to Zig's fast mode, and `-I llvm-project/libc` in place of the copy of its headers.

## Updating

`pins` lists every upstream input with its version and checksum or commit: the LLVM tag, glibc, musl, the mingw-w64 commit, the Linux kernel tag, commit and header digest, zlib, zstd, SQLite, Box2D and the macOS SDK the headers came from. `bootstrap` reads the LLVM tag from it. One command per component fetches the pinned upstream, checks it, runs the tool that rewrites the data, and updates `pins`:

| Command | Fetches | Checks | Writes |
|---|---|---|---|
| `./update glibc 2.44` | tag `glibc-2.44` of sourceware's glibc | the commit the tag names | `lib/libc/glibc` through `update_glibc` |
| `./update musl <commit>` | that musl commit from `https://git.musl-libc.org/git/musl`, or `https://github.com/bminor/musl` if unreachable | the commit | `lib/libc/musl` |
| `./update mingw <commit>` | that mingw-w64 commit | the commit | `lib/libc/mingw` through `update_mingw` |
| `./update linux v7.4` | the tag of the stable kernel tree | the commit the tag names | the `*-linux-any` directories of `lib/libc/include`, on Linux or in a Docker container, and `linux_version`, `linux_commit` and `linux_headers_sha256` in `pins` |
| `./update zlib 1.3.2` | the release archive of zlib | the same checksum from github.com and zlib.net | `zlib_version` and `zlib_sha256` in `pins` |
| `./update zstd 1.5.7` | the release archive of zstd | the checksum zstd publishes beside it | `zstd_version` and `zstd_sha256` in `pins` |
| `./update sqlite 3550000 2026` | the source and amalgamation archives of SQLite | their checksums, recorded | `sqlite_version`, `sqlite_year`, `sqlite_sha256`, `sqlite_amalgamation_version` and `sqlite_amalgamation_sha256` in `pins` |
| `./update box2d 3.2.0` | the release archive of Box2D | its checksum, recorded | `box2d_version` and `box2d_sha256` in `pins` |
| `./update macos 27.3 <url>` | the Command Line Tools SDK package of that macOS SDK, from Apple's software update catalog | its checksum, recorded; without arguments the pinned package's | `macos_sdk`, `macos_sdk_url` and `macos_sdk_sha256` in `pins`, and `lib/libc/include/any-darwin-any`, `lib/libc/darwin` |
| `./update llvm llvmorg-23.1.9` | the tag of llvm-project | the commit the tag names, and that every file in `patches` applies | `llvm_tag` and `llvm_commit` in `pins` |

Without a version the pinned one is fetched again. Review the result with `git diff`. `glibc`, `musl` and `mingw` are taken pristine from upstream and apply no patch. `update_mingw` copies the CRT startup sources and headers that upstream's `Makefile.am` builds into `libmingw32` for the targets tonic builds, writes the import definitions and merged library list, and deletes anything upstream no longer provides; every other file is copied from upstream unchanged.

`./update --check [component]` regenerates every component from `pins` in a scratch folder and compares it with the committed data, so a hand edit or a stale pin shows. It compares the LLVM source by applying the patches. On Linux it reproduces the kernel headers with `make headers_install` for every architecture and compares them with the committed `*-linux-any` directories; on macOS and Windows it verifies the committed headers, their names, the kernel tag and commit against `linux_headers_sha256` in `pins`. These stay outside it and are refreshed by hand: `glibc/abilists`, `musl/libc.S` (`gen_stubs`) and the header trees `process_headers` writes.

A musl update fetches the pinned commit shallowly from `git.musl-libc.org`, falling back to `github.com/bminor/musl` when that host is unreachable.

### macOS headers

`./update macos` downloads the pinned Command Line Tools SDK package (Apple publishes it without an Apple ID in its software update catalog, `https://swscan.apple.com/content/catalogs/others/index-27-26-15-14-13-12-10.16-10.15-10.14-10.13-10.12-10.11-10.10-10.9-mountainlion-lion-snowleopard-leopard.merged-1.sucatalog.gz`, as the product `Command Line Tools for Xcode`), checks its SHA-256, extracts `usr/include`, `usr/lib/libSystem.B.tbd` and `SDKSettings.json` of the SDK with `extract_pkg`, and preprocesses `tools/macos-headers.c` for `aarch64-macos.<version>` and `x86_64-macos.<version>` with a built `tonic` (`build/stage1/out/tonic`, or `TONIC_EXECUTABLE`), whose only system include path is the SDK's `usr/include`. The headers each dependency file lists, united, are `lib/libc/include/any-darwin-any`; `libSystem.tbd` is the SDK's `libSystem.B.tbd`, and `SDKSettings.json` holds the SDK version. No Mac, `pkgutil` or `xcrun` takes part, so any host regenerates it, and `./update --check macos` compares the result with the committed data.

To list the headers of a new SDK as a starting point for `tools/macos-headers.c`, run `gen_macos_headers_source <SDK>/usr/include`. A header that the preprocessing does not reach but a program may include directly goes into `tools/macos-headers.c`.

### Moving to a new LLVM

`./update llvm <tag>` stops and leaves `pins` as it was when a patch in `patches` does not apply to the new tag. Port that patch by editing the file in `llvm-project`, regenerating the patch with `git diff`, and running the command again. A bump also touches:

- `bootstrap`: `llvm_flags`, the CMake options, which LLVM renames now and then.
- `src/cc1_main.cpp` and `src/cc1as_main.cpp`, adapted from clang's `tools/driver/cc1_main.cpp` and `cc1as_main.cpp`, and `src/ar_main.cpp`, from `llvm-ar.cpp`: compare each with the new tag's file.
- `src/driver.cpp` and `src/linkers.cpp`, which call clang's driver and lld's entry points.
- `tools/build_pieces.cpp`: the libunwind source list and the compiler-rt builtins build.
- `tests/determinism.sh`: the digests it prints change with the compiler.

The next `./bootstrap` sees a different configuration digest in `build/stage1/llvm/.configuration` and rebuilds LLVM, which takes hours; with an unchanged tag and flags it keeps the install.

## Refreshing the musl sources

`lib/libc/musl` is upstream musl at commit `7813e9119eb5fe681b6750b8a033a0490bca0941` (2026-10-14, `regex: avoid int overflow in regcomp`), selected and copied whole by `./update musl`; it carries no local patch. The tree has `src`, `crt`, `compat`, `arch`, `include`, `COPYRIGHT`, `crt/{crt1,rcrt1,Scrt1}.c`, `ldso/dlstart.c` and `libc.S`, leaving out the `microblaze`, `or1k` and `sh` architectures (under `arch` and every `src` directory), `crt/crti.c`, `crt/crtn.c` and the per-architecture `crt` directories (they build musl's `crti.o` and `crtn.o`, which no tonic link uses), `ldso/dynlink.c`, and the `*.h.in` templates and `arch.mak` files. Files carried locally that this upstream tree lacks: `src/internal/version.h` (generated by musl's build), the Hexagon directories under `arch` and `src`, `src/fenv/loongarch64/fenv-sf.c`, `src/time/x32` and `libc.S`.

Upstream's git tree has no generated `bits/alltypes.h` or `bits/syscall.h`. For a new landing, `bits/alltypes.h` is generated from `arch/<arch>/bits/alltypes.h.in` and `include/alltypes.h.in` with `sed -f tools/mkalltypes.sed` (upstream's Makefile recipe), and `bits/syscall.h` from `arch/<arch>/bits/syscall.h.in` keeping only the `s/__NR_/SYS_/p` lines.

To move to a new musl commit:

1. `./update musl <commit>` fetches the commit shallowly, replaces `src`, `crt`, `compat`, `arch`, `include` and `COPYRIGHT` as above (leaving out what is not carried and keeping the files only in this tree), and records `musl_commit` in `pins`.
2. Run `process_headers --abi musl` over per-architecture installs of the new tree and copy the result into `lib/libc/include`, regenerating the two `bits` headers above per architecture.
3. Run `gen_stubs` over per-architecture builds of the new tree and copy its output to `lib/libc/musl/libc.S`.

What a new architecture's landing must re-check: no Zig-only hunks are carried, and these were left out of this landing for architectures tonic does not build yet:

| File | Difference from upstream in Zig's tree |
| --- | --- |
| `arch/powerpc64/crt_arch.h` | the `nop` after `bl START "_c"` is absent |
| `arch/riscv32/bits/signal.h` | `SA_RESTORER` is defined rather than removed |
| `arch/riscv32/syscall_arch.h` | `SYSCALL_CLOBBERLIST` lacks the v0-v31 and vector CSR clobbers |
| `arch/riscv64/syscall_arch.h` | `SYSCALL_CLOBBERLIST` lacks the v0-v31 and vector CSR clobbers |
| `arch/s390x/crt_arch.h` | `lghi %r14, 0` at `_start` is absent |
| `arch/x32/bits/signal.h` | `#define __SI_CLOCK_PAD` is absent |
| `include/elf.h` | the `R_HEX_*` Hexagon relocation constants (0-98) are absent |
| `include/signal.h` | `si_utime` and `si_stime` are not split into separate fields with `__si_*_pad` under `__SI_CLOCK_PAD` |
