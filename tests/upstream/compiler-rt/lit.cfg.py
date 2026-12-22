import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))

import expectations

kind = lit_config.params["kind"]
suite = lit_config.params["suite"]
target = lit_config.params["target"]
llvm = Path(lit_config.params["llvm"])
tools = Path(lit_config.params["tools"])
compiler = lit_config.params["bin"] + "/clang"
work = Path(lit_config.params["work"])
tests = llvm / "compiler-rt/test"
arch = {"arm64": "aarch64"}.get(target.split("-")[0], target.split("-")[0])
darwin = "-apple-" in target
system = "Darwin" if darwin else "Linux"
test_arch = "arm64" if darwin and arch == "aarch64" else arch
flags = f"--target={target}"


def ask(*arguments):
    return subprocess.run([compiler, flags, *arguments], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=True).stdout


def libraries():
    if kind == "clang":
        return ask("-print-runtime-dir").strip()
    (work / "lib").mkdir(parents=True, exist_ok=True)
    source = work / "empty.c"
    source.write_text("int main(void) { return 0; }\n", encoding="utf-8")
    link = ask("-v", str(source), "-o", str(work / "empty")).splitlines()[-1]
    found = [Path(directory, "libcompiler_rt.a") for directory in re.findall(r" -L(\S+)", link)]
    found = next(library for library in found if library.exists())
    link = work / "lib" / ("libclang_rt.osx.a" if darwin else "libclang_rt.builtins.a")
    link.unlink(missing_ok=True)
    link.symlink_to(found)
    return str(work / "lib")


def sources():
    triple = re.sub(r"-(?:apple-macosx|unknown-)", lambda found: "-macos" if "apple" in found[0] else "-", re.sub(r"[\d.]+$", "", target))
    listed = (HERE.parents[2] / "tools/pieces" / f"builtins-{triple.replace('arm64', 'aarch64')}.txt").read_text(encoding="utf-8")
    return ";".join(dict.fromkeys("librt_has_" + Path(line.split()[1]).name.partition(".")[0] for line in listed.splitlines()))


SUITES = {
    "asan": ("asan", "asan/lit.site.cfg.py.in"),
    "builtins": ("builtins/Unit", "builtins/Unit/lit.site.cfg.py.in"),
    "tsan": ("tsan", "tsan/lit.site.cfg.py.in"),
    "ubsan": ("ubsan", "ubsan/lit.site.cfg.py.in"),
}
root, template = SUITES[suite]
work.mkdir(parents=True, exist_ok=True)
output = libraries()
values = {
    "LIT_SITE_CFG_IN_HEADER": "import os, sys",
    "COMPILER_RT_BINARY_DIR": work,
    "COMPILER_RT_SOURCE_DIR": llvm / "compiler-rt",
    "COMPILER_RT_DEFAULT_TARGET_TRIPLE": target,
    "COMPILER_RT_DEFAULT_TARGET_ARCH": test_arch,
    "COMPILER_RT_RESOLVED_TEST_COMPILER": compiler,
    "COMPILER_RT_TEST_COMPILER_ID": "Clang",
    "COMPILER_RT_RESOLVED_OUTPUT_DIR": output,
    "COMPILER_RT_RESOLVED_EXEC_OUTPUT_DIR": output,
    "COMPILER_RT_RESOLVED_LIBRARY_OUTPUT_DIR": output,
    "COMPILER_RT_HAS_LLD_PYBOOL": True,
    "COMPILER_RT_TEST_USE_LLD_PYBOOL": kind == "clang",
    "COMPILER_RT_HAS_START_GROUP_PYBOOL": not darwin,
    "COMPILER_RT_HAS_NO_DEFAULT_CONFIG_FLAG_PYBOOL": True,
    "COMPILER_RT_INTERCEPT_LIBDISPATCH_PYBOOL": darwin,
    "LLVM_ENABLE_PER_TARGET_RUNTIME_DIR_PYBOOL": not darwin,
    "LLVM_BINARY_DIR": work,
    "LLVM_BUILD_MODE": "Release",
    "LLVM_LIBRARY_OUTPUT_INTDIR": work / "lib",
    "LLVM_LIT_TOOLS_DIR": "",
    "LLVM_MAIN_SRC_DIR": llvm / "llvm",
    "LLVM_TOOLS_DIR": tools,
    "Python3_EXECUTABLE": sys.executable,
    "HOST_ARCH": test_arch,
    "HOST_OS": system,
    "CAN_SYMBOLIZE": True,
    "HAVE_RPC_XDR_H": False,
    "SANITIZER_CAN_USE_CXXABI_PYBOOL": True,
    "SANITIZER_TEST_CXX_LIBNAME": "libc++",
    "ASAN_LIT_SOURCE_DIR": tests / "asan",
    "ASAN_TEST_BITS": 64,
    "ASAN_TEST_CONFIG_SUFFIX": f"-{test_arch}-{system.lower()}",
    "ASAN_TEST_DYNAMIC": darwin,
    "ASAN_TEST_TARGET_CC": compiler,
    "BUILTINS_LIT_SOURCE_DIR": tests / "builtins",
    "BUILTINS_LIT_SOURCE_FEATURES": sources() if suite == "builtins" else "",
    "BUILTINS_TEST_CONFIG_SUFFIX": f"-{test_arch}-{system.lower()}",
    "BUILTINS_TEST_TARGET_CFLAGS": f"{flags} -DCOMPILER_RT_HAS_FLOAT16",
    "CMAKE_CURRENT_SOURCE_DIR": tests / root,
    "CONFIG_NAME": f"Standalone-{test_arch}",
    "TSAN_HAS_LIBCXX": False,
    "TSAN_LIT_SOURCE_DIR": tests / "tsan",
    "TSAN_TEST_CONFIG_SUFFIX": f"-{test_arch}",
    "TSAN_TEST_DEFLAKE_THRESHOLD": 10,
    "UBSAN_LIT_TESTS_DIR": tests / "ubsan",
    "UBSAN_LIT_TEST_MODE": "Standalone",
}
for name in ("ASAN", "TSAN", "UBSAN"):
    values[f"{name}_TEST_APPLE_PLATFORM"] = "osx"
    values[f"{name}_TEST_APPLE_TARGET_IS_HOST_PYBOOL"] = True
    values[f"{name}_TEST_MIN_DEPLOYMENT_TARGET_FLAG"] = "-mmacosx-version-min"
for name in ("ASAN", "BUILTINS", "TSAN", "UBSAN"):
    values[f"{name}_TEST_TARGET_ARCH"] = test_arch
    values.setdefault(f"{name}_TEST_TARGET_CFLAGS", flags)
absent = re.compile(r"ANDROID\w*|\w+_PYBOOL|UBSAN_TEST_USE_\w+")


def fill(source, output):
    def value(match):
        name = match[1]
        if name in values:
            return str(values[name])
        if absent.fullmatch(name):
            return "False"
        return ""

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(re.sub(r"@(\w+)@", value, (tests / source).read_text(encoding="utf-8")), encoding="utf-8")
    return str(output)


fill("lit.common.configured.in", work / "test/lit.common.configured")
lit_config.load_config(config, fill(template, work / "lit.site.cfg.py"))
config.available_features.update({"lld", "lto"})
config.test_exec_root = str(work / "tests")
entries = [] if kind == "clang" else expectations.read_entries(HERE / "excluded.txt", suite, target, config.test_source_root)
config.test_format = expectations.Expecting(config.test_format, entries, lit_config.params.get("only"))
