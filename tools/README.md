# Sysroot update tools

These regenerate the data under `lib/libc`. They are built with `cmake -DTONIC_BUILD_TOOLS=ON` and need only a C++17 compiler.

| Tool | Input | Writes |
|---|---|---|
| `update_glibc <glibc source> <tonic>` | a glibc source tree | `lib/libc/glibc` |
| `update_mingw <tonic> <mingw-w64 source>` | a mingw-w64 source tree | `lib/libc/mingw`, including `merged-import-libs.txt` |
| `update_linux_headers --search-path <dir> --out <dir>` | `make headers_install` output per architecture, as `<dir>/<arch>/include` | `any-linux-any` and one `<arch>-linux-any` per architecture, to copy into `lib/libc/include` |
| `fetch_macos_headers [--sysroot <SDK>] [cc args]` | a macOS SDK, `macos-headers.c` in the working directory and a `headers` directory | `headers/<arch>-macos.<major>-none`; the union of both is `lib/libc/include/any-darwin-any` |
| `gen_macos_headers_source <SDK>/usr/include` | an SDK header directory | a list of every header, as a starting point for `macos-headers.c` |

`lib/libc/darwin/libSystem.tbd` is the SDK's `usr/lib/libSystem.B.tbd`.
