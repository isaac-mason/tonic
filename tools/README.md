# Sysroot update tools

These regenerate the data under `lib/libc`. They are built with `cmake -DTONIC_BUILD_TOOLS=ON` and need only a C++17 compiler.

| Tool | Input | Writes |
|---|---|---|
| `update_glibc <glibc source> <tonic>` | a glibc source tree | `lib/libc/glibc` and `lib/libc/include/generic-glibc` |
| `update_glibc_symbols <dir> <tonic>` | the libraries of one glibc package per version and architecture, as `<dir>/<version>-<arch>` | `lib/libc/glibc/symbol-changes` |
| `update_bsd start <freebsd\|netbsd\|openbsd> <source> <tonic>` | the start files' part of a BSD source tree | `lib/libc/<system>` |
| `update_bsd headers <system> <set> <directory> [<machine>]` | a BSD's unpacked header set | the set's C library headers as plain files |
| `update_bsd guard <system> <generic headers>` | a BSD's merged headers | the same headers with their version guards |
| `update_bsd assym <genassym output> <tonic>` | the output of NetBSD's `sysident_assym.cf` | `lib/libc/netbsd/lib/csu/common/sysident_assym.h` |
| `update_mingw <tonic> <mingw-w64 source> <headers build>` | a mingw-w64 source tree and its configured `mingw-w64-headers` | `lib/libc/mingw`, `lib/libc/include/any-windows-any` and `tools/pieces/mingw-*-sources.txt` |
| `update_linux_headers --search-path <dir> --out <dir>` | `make headers_install` output per architecture, as `<dir>/<arch>/include` | `any-linux-any` and one `<arch>-linux-any` per architecture |
| `extract_pkg <package> <directory> <path> [--only <path>]...` | a macOS installer package and a path in its payload | the files below `<path>` |
| `fetch_macos_headers --include <SDK>/usr/include --frameworks <SDK>/System/Library/Frameworks --out <directory> <depfile>...` | dependency files from preprocessing `tools/macos-headers.c` per architecture | the SDK headers they list, united |
| `cut_ios_stub libSystem.tbd <target> <left-out names>` | the Mac's `libSystem.tbd`, a list of names that the iPhone or its simulator lacks | the stub of that system, on standard output |
| `gen_macos_headers_source <SDK>/usr/include` | an SDK header directory | a list of every header, on standard output |
| `process_headers --abi <glibc\|musl\|freebsd\|netbsd\|openbsd> --search-path <dir> --out <dir>` | one install per target as `<dir>/<triple>/usr/include` (glibc) or `<dir>/<arch>/usr/local/musl/include` (musl) | `generic-<abi>` and one `<arch>-linux-<abi>` per target |
| `source_lists.cmake` (`-DLLVM_SOURCE=<llvm-project> -DOUTPUT=<dir>`) | the `CMakeLists.txt` files of the LLVM runtimes | `*-sources.txt` for `tools/pieces` |
| `gen_stubs <dir>` | `<dir>/<arch>/lib/libc.so` from a musl build per architecture | `libc.S` on standard output |

The generated data lives in `lib/libc`: `glibc`, `musl` and `mingw` hold upstream source trees, `darwin` holds the SDK's headers in `usr/include`, `libSystem.tbd` (its `usr/lib/libSystem.B.tbd`), the stubs of the iPhone and its simulator cut from it, and `SDKSettings.json`, and `include` holds the header sets `any-linux-any`, `any-windows-any`, `generic-glibc`, `generic-musl`, `generic-freebsd`, `generic-netbsd`, `generic-openbsd`, and per-architecture `<arch>-linux-any`, `<arch>-linux-gnu`, `<arch>-linux-musl`, `<arch>-freebsd-none`, `<arch>-netbsd-none` and `<arch>-openbsd-none` trees. `freebsd`, `netbsd` and `openbsd` hold the start files of each system, in its own folder layout, and its symbol list `abilists`. `bootstrap` installs the headers, `libcxx/include` and `libcxxabi/include` under `<install>/lib`.

## Updating

`pins` lists every upstream input with its version and checksum or commit. `./update <component> [version]` fetches the pinned upstream, checks it and rewrites its data; without a version it fetches the pinned one again. `./update --check [component]` regenerates every component from `pins` in a scratch folder and compares it with the committed data. Components: `llvm`, `glibc`, `musl`, `freebsd`, `netbsd`, `openbsd`, `mingw`, `linux`, `macos`, `zlib`, `zstd`, `sqlite`, `box2d`.

`update` writes the licence texts of glibc, Linux, musl and mingw-w64 with their files; `linux_licences.sh <Linux source> <headers> <out>` copies the texts that the SPDX tags of the headers name. The three in `lib/libc/darwin` are not in the SDK: `APPLE_LICENSE` and `APPLE_LICENSE-1.1` are from Apple's xnu (`main` and `xnu-123.5`) and `SWIFT-LICENSE.txt` is `https://www.swift.org/LICENSE.txt`. Every path that `NOTICES` names on a line of its own is installed by `bootstrap` and required in a release.

After a change of version, compare the new licence with `NOTICES` and correct its heading. `tests/notices.sh` fails until it names the version in `pins`.

### LLVM

1. `./update llvm <tag>` updates `llvm_tag` and `llvm_commit` in `pins` and the LLVM lists in `tools/pieces`. It needs a built `tonic` at `build/stage1/out/tonic` or `TONIC_EXECUTABLE`.
2. Compare `src/ar_main.cpp`, `src/driver.cpp` and `src/linkers.cpp` with the new tag's files, adjust `llvm_flags` in `bootstrap`, and update the digests in `tests/determinism.sh`.
3. `./bootstrap`.

### glibc

1. Run `process_headers --abi glibc` over per-architecture installs of the new version, and replace the `*-linux-gnu` directories of `lib/libc/include` with its output.
2. `./update glibc <version>` updates the `glibc_*` lines of `pins`, `lib/libc/glibc` and `lib/libc/include/generic-glibc`. It refuses a new version while the `*-linux-gnu` directories are the old version's.
3. Replace `lib/libc/glibc/abilists` with Zig's for that version and run `tools/glibc_n32_time64.py lib/libc/glibc/abilists`, as Zig's has none of the 64-bit time functions of MIPS n32. Add a package of that version for each architecture to `tools/glibc-packages.txt`, and run `tools/update_glibc_symbols.sh`. It needs `bsdtar`.
4. `./update glibc` and `./update --check glibc`.

### musl

1. `./update musl <commit>` updates `musl_commit` and `musl_files_sha256` in `pins` and replaces `lib/libc/musl`, `lib/libc/include/generic-musl` and the `*-linux-musl*` directories. musl has no hexagon port: its files stay as they are.
2. Run `gen_stubs` over per-architecture builds and copy its output to `lib/libc/musl/libc.S`.
3. `./update musl` and `./update --check musl`.

### FreeBSD, NetBSD and OpenBSD

1. `./update freebsd <release> <armv7 package version>`, `./update netbsd <release>` or `./update openbsd <release>` updates the system's lines in `pins`, its start files and its header sets. NetBSD also needs a built `tonic` at `build/stage1/out/tonic` or `TONIC_EXECUTABLE`, which runs its `genassym.sh`.
2. A new set is checked against the project's published checksum before its own is pinned: `MANIFEST` for FreeBSD, `SHA256` for OpenBSD, and `SHA512` for NetBSD, which publishes no SHA-256. The signatures of those lists are not checked.
3. FreeBSD releases no armv7 set, so armv7 comes from the `FreeBSD-clibs-dev` package, whose checksum is in `packagesite.yaml` of the same repository (a BLAKE2b-512 sum in zbase32). Compare it by hand before committing the pin. The repository keeps only the latest patch level, so the pinned address stops working when a new one is published. That package is patched and the release sets are not, so only `machine`, `fenv.h`, `float.h` and `floatingpoint.h` are taken from it.
4. The sets hold the headers of other libraries too. `tools/update_bsd.cpp` lists those left out; a release that adds a library adds to the list.
5. `abilists` come from a separate project: replace each with Zig's for that release.
6. `./update --check <system>`.

The header sets are upstream's apart from the version guards, which let one set serve every version of its system. `update_bsd guard` writes them, and stops if a release has moved a line it looks for.

| System | Guard |
|---|---|
| FreeBSD | `sys/param.h` and `osreldate.h` leave `__FreeBSD_version` to the compiler |
| | every header of `ssp` refuses FreeBSD before 15, and every header that includes one does so only from FreeBSD 15 |
| NetBSD | `sys/param.h` leaves `__NetBSD_Version__` to the compiler |
| | `pthread.h` declares the aliases of NetBSD 11.0 only from 11.0 |
| OpenBSD | `sys/param.h` takes `OpenBSD` from `___OpenBSD` and leaves `OpenBSD<major>_<minor>` to the compiler. `src/sysroot.cpp` holds the month, which is the release's own |

The start files are upstream's apart from FreeBSD's `riscv/crt1_s.S`, where `update_bsd start` marks the end of the stack as FreeBSD does for its other CPUs.

### mingw-w64

1. `./update mingw <commit>` updates `mingw_commit` in `pins` and rewrites `lib/libc/mingw`, `lib/libc/include/any-windows-any` and `tools/pieces/mingw-*-sources.txt`.
2. `./update --check mingw`.

### Linux kernel headers

1. `./update linux <tag>` updates `linux_version`, `linux_commit` and `linux_headers_sha256` in `pins` and the `*-linux-any` directories of `lib/libc/include`; it runs `make headers_install` on Linux or in a Docker container.
2. `./update --check linux`.

### macOS SDK

1. Find the Command Line Tools SDK package address for the version in Apple's software update catalog, and run `./update macos <version> <url>`. It updates `macos_sdk`, `macos_sdk_url` and `macos_sdk_sha256` in `pins`, extracts `usr/include`, `usr/lib/libSystem.B.tbd`, `SDKSettings.json` and `CoreFoundation`, and rewrites `lib/libc/darwin`. It needs a built `tonic` at `build/stage1/out/tonic` or `TONIC_EXECUTABLE`.
2. A header that preprocessing `tools/macos-headers.c` does not reach but a program may include directly goes into `tools/macos-headers.c`; `gen_macos_headers_source <SDK>/usr/include` lists a new SDK's headers as a starting point.
3. `./update --check macos`.
