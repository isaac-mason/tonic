"""Run the Clang parts of the pinned LLVM x64 Windows release build."""

import sys
from pathlib import Path


def recipe(source, version, stage):
    batch = (source / "llvm/utils/release/build_llvm_release.bat").read_text()

    def section(start, end):
        pos = batch.rindex("\n" + start + "\n") + 1
        return batch[pos:batch.index("\n" + end, pos) + 1]

    # Reuse the release script's downloads, checksums, dependency builds, flags,
    # stage compiler selection and profile generation. No installer or test suite.
    script = f"""@echo on
setlocal enabledelayedexpansion
set package_version={version}
set build_dir=%cd%
set llvm_src={source}
set arch=amd64
set force-msvc=true
set PYTHONHOME={sys.base_prefix}
"""
    script += section("set libxml_version=2.9.12", "set common_lldb_flags=")
    script += section("mkdir build_%arch%_stage0", "cmake -GNinja %cmake_flags%")
    if stage == "bootstrap":
        script += r"""cmake -GNinja %cmake_flags% -DLLVM_TARGETS_TO_BUILD=Native ^
 -DLLVM_ENABLE_RUNTIMES=compiler-rt -DCOMPILER_RT_BUILD_SANITIZERS=OFF ^
 -DCOMPILER_RT_BUILD_XRAY=OFF -DCOMPILER_RT_BUILD_LIBFUZZER=OFF %llvm_src%\llvm || exit /b 1
ninja clang lld llvm-ar llvm-rc llvm-profdata runtimes || exit /b 1
"""
    elif stage == "release":
        script += "cd ..\n"
        script += section("REM CMake expects the paths that specifies the compiler and linker to be",
                          "cmake -GNinja %cmake_flags%")
        script += r"""cmake -GNinja %cmake_flags% %cmake_profile_flags% %llvm_src%\llvm || exit /b 1
ninja clang || exit /b 1
"""
    else:
        raise ValueError(stage)
    script += "exit /b 0\n"
    script += section(":verify_checksum", ":: Parse command line arguments.")
    # An empty training run must never silently fall through to the merge.
    train = "ninja tools/clang/lib/Sema/CMakeFiles/obj.clangSema.dir/Sema.cpp.obj\n"
    if script.count(train) != 1:
        raise ValueError("unexpected Windows PGO training command")
    return script.replace(train, train.rstrip() + " || exit /b 1\n")


if __name__ == "__main__":
    Path("build-clang.cmd").write_text(recipe(Path("upstream").resolve(), *sys.argv[1:]))
