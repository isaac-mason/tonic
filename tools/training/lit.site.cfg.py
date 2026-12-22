import os
import sys
from pathlib import Path

import lit.formats

project = Path(lit_config.params["llvm"]).resolve()
training = project / "clang/utils/perf-training"
compiler = Path(lit_config.params["tonic"]).resolve().as_posix()
tools = Path(lit_config.params["tools"]).resolve().as_posix()
target = lit_config.params["target"]
suffix = ".exe" if os.name == "nt" else ""

config.name = "Clang Perf Training"
config.suffixes = [".cpp", ".test"]
config.test_source_root = str(training)
config.test_exec_root = lit_config.params["work"]
config.test_format = lit.formats.ShTest(os.environ.get("LIT_USE_INTERNAL_SHELL") == "0")
config.environment["LLVM_PROFILE_FILE"] = "perf-training-%4m.profraw"
config.environment["CMAKE_BUILD_PARALLEL_LEVEL"] = lit_config.params["jobs"]
for name in ("TONIC_GLOBAL_CACHE_DIR", "TONIC_JOBS", "LOCALAPPDATA"):
    if name in os.environ:
        config.environment[name] = os.environ[name]

cc = f'"{compiler}" cc -target {target}'
cxx = f'"{compiler}" c++ -target {target}'
helper = f'"{Path(sys.executable).as_posix()}" "{training.as_posix()}/perf-helper.py" cc1'
flags = [
    f'-DCMAKE_C_COMPILER="{compiler};cc;-target;{target}"',
    f'-DCMAKE_CXX_COMPILER="{compiler};c++;-target;{target}"',
    f'-DCMAKE_ASM_COMPILER="{compiler};cc;-target;{target}"',
    f'-DCMAKE_AR="{tools}/llvm-ar{suffix}"',
    f'-DCMAKE_RANLIB="{tools}/llvm-ranlib{suffix}"',
    "-DCMAKE_LINK_DEPENDS_USE_LINKER=OFF",
    lit_config.params["host_libraries"],
]
if os.name == "nt":
    flags.append(f'-DCMAKE_RC_COMPILER="{tools}/llvm-rc.exe"')
config.substitutions.extend([
    ("%clang_cpp_skip_driver", f"{helper} {cxx}"),
    ("%clang_cpp", cxx),
    ("%clang_skip_driver", f"{helper} {cc}"),
    ("%clang", cc),
    ("%cmake_compiler_args", " ".join(flags)),
    ("%cmake_generator", "Ninja"),
    ("%cmake", "cmake"),
    ("%llvm_src_dir", f'"{project.as_posix()}/llvm"'),
    ("%perf_wrapper", ""),
])
