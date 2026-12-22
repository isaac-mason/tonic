# Object comparison on arm64 macOS

The reference was unmodified Clang 23.1.8 at `8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3`, built with `clang/cmake/caches/Release.cmake` (ThinLTO and IR PGO). The original tonic driver was at `76a63fb`. Both compiled absolute source paths from a directory under the repository with `-target x86_64-linux-musl -O2 -c`. The comparison hashes complete object files, including metadata.

| Corpus | Original matches | Corrected matches |
|---|---:|---:|
| SQLite | 0/1 | 1/1 |
| C++ tools | 0/9 | 9/9 |
| Real projects | 1/125 | 125/125 |

## Reproduce

Set `old`, `tonic` and `clang` to the original tonic, the corrected tonic and the reference executable. Keep each tonic beside its own `lib`. Run these commands from the root of the corrected checkout.

```sh
TONIC_REAL_FETCH_ONLY=1 TONIC_REAL_PROJECTS="zstd sqlite box2d" tests/real/run.sh "$tonic" build/r3
mkdir -p build/r3/before build/r3/after
python3 -B tests/bar/compile.py "$old" "$clang" build/r3/source build/r3/before
# The original driver exits 1 after saving all the comparisons.
python3 -B tests/bar/compile.py "$tonic" "$clang" build/r3/source build/r3/after
classify_real_object() {
    python3 -B tests/bar/classify.py "$old" "$tonic" "$clang" build/r3/source "$@"
}
classify_real_object --jobs 3
```

For each real project file, the diagnostic first checks the three compilers with their default settings. It then restores combinations of old options on the corrected tonic alone, starting with one option group at a time. Every old mismatch was reproduced byte for byte. Each file appears in one row, grouped by the smallest combination that reproduced it.

| Difference in the original driver | Files | Example | Rerun |
|---|---:|---|---|
| Missing compiler identification metadata only | 4 | zstd `lib/common/debug.c` | `classify_real_object --only /debug.c` |
| Missing identification and different code generation from disabling position independent code | 36 | SQLite `sqlite3.c` | `classify_real_object --only /sqlite3.c` |
| Both differences above and rewritten file paths in macros | 84 | SQLite `test/fuzzcheck.c` | `classify_real_object --only /fuzzcheck.c` |
| Already identical | 1 | zstd `huf_decompress_amd64.S` | `classify_real_object --only /huf_decompress_amd64.S` |

The missing ELF `.comment` affected 124 files. The old driver passed `-fno-ident`. Clang emits its full version through [CodeGenModule.cpp](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/clang/lib/CodeGen/CodeGenModule.cpp#L8543-L8551). Both tonic stages now use LLVM's release repository URL and revision through [GenerateVersionFromVCS.cmake](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/llvm/cmake/modules/GenerateVersionFromVCS.cmake#L39-L41).

The `-fno-pic` override affected 120 files. Clang [defaults to PIE on musl](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/clang/lib/Driver/ToolChains/Linux.cpp#L944-L947). For example, the old hello program used an absolute `R_X86_64_32` relocation for a string. Clang and the corrected driver use a PC-relative `R_X86_64_PC32` relocation.

Rewriting `__FILE__` affected 84 files. Clang [applies file and macro prefix maps to macros](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/clang/lib/Driver/ToolChains/Clang.cpp#L307-L319). Tonic confines its default maps to debug information. Its own cross build requests file prefix maps explicitly. No mismatch required a timestamp override. The driver now respects [Clang's SOURCE_DATE_EPOCH handling](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/clang/lib/Driver/ToolChains/Clang.cpp#L1201-L1204).

All nine C++ tools also needed libc++ visibility annotations. In `tools/extract_pkg.cpp`, the old override changed hidden inline definitions to `dso_local`. Restoring [libc++'s visibility attributes](https://github.com/llvm/llvm-project/blob/8bd1f7f0e77138b8a5a310dd1d74e74510aa32a3/libcxx/include/__configuration/attributes.h#L85-L94) made both the IR and the object match. The library build retains its private flags.
