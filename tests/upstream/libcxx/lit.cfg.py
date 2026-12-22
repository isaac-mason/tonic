import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
llvm = Path(lit_config.params["llvm"])
sys.path[:0] = [str(HERE.parent), str(llvm / "libcxx/utils")]

import expectations
import libcxx.test.config
import libcxx.test.features
import libcxx.test.format
import libcxx.test.params

kind = lit_config.params["kind"]
suite = lit_config.params["suite"]
target = lit_config.params["target"]
compiler = lit_config.params["bin"] + "/clang++"


def find(library):
    return subprocess.run([compiler, f"--target={target}", f"-print-file-name={library}"],
                          stdout=subprocess.PIPE, text=True, check=True).stdout.strip()


def modules():
    manifest = Path(find("libc++.modules.json"))
    with open(manifest, encoding="utf-8") as file:
        sources = {module["logical-name"]: module["source-path"] for module in json.load(file)["modules"]}
    return str((manifest.parent / sources["std"]).parent)


flags = ["-pthread"]
link = []
if kind == "clang":
    flags.append("-stdlib=libc++")
    link = ["-nostdlib++"]
    for library in ("libc++.a", "libc++abi.a"):
        link.append(find(library))
    link += ["-rtlib=compiler-rt", "-unwindlib=libunwind", "-static-libgcc", "-fuse-ld=lld"]
    if target.endswith("-musl"):
        link.append("-static")
source = llvm / suite
includes = [f"-I{llvm}/libcxx/test/support"]
if suite == "libcxxabi":
    includes += [f"-I{llvm}/libcxx/src", "-D_LIBCPP_ENABLE_CXX17_REMOVED_UNEXPECTED_FUNCTIONS"]

lit_config.params.update(compiler=compiler, target_triple=target, enable_experimental="False", enable_benchmarks="no")
config.name = {"libcxx": "libc++", "libcxxabi": "libc++abi"}[suite]
config.test_source_root = str(source / "test")
config.test_exec_root = lit_config.params["work"]
config.recursiveExpansionLimit = 10
entries = [] if kind == "clang" else expectations.read_entries(HERE / "excluded.txt", suite, target, config.test_source_root)
config.test_format = expectations.Expecting(libcxx.test.format.CxxStandardLibraryTest(), entries, lit_config.params.get("only"))
config.substitutions.extend([
    ("%{libcxx-dir}", str(llvm / "libcxx")),
    ("%{libcxx}", str(llvm / "libcxx")),
    ("%{libcxxabi}", str(llvm / "libcxxabi")),
    ("%{llvm}", str(llvm / "llvm")),
    ("%{python}", f'"{sys.executable}"'),
    ("%{flags}", " ".join(flags)),
    ("%{compile_flags}", " ".join(includes)),
    ("%{link_flags}", " ".join(link)),
    ("%{benchmark_flags}", ""),
    ("%{module-dir}", modules()),
    ("%{test-tools-dir}", config.test_exec_root + "/tools"),
    ("%{exec}", "%{executor} --execdir %{temp} -- "),
])
libcxx.test.config.configure(libcxx.test.params.DEFAULT_PARAMETERS, libcxx.test.features.DEFAULT_FEATURES, config, lit_config)
