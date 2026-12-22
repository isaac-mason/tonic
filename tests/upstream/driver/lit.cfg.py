import os
import platform
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import lit.llvm

sys.path.insert(0, os.path.dirname(__file__))
import format as driver_format

llvm = Path(lit_config.params["llvm"]).resolve()
tools = Path(lit_config.params["tools"]).resolve()
compiler = Path(lit_config.params["tonic"]).resolve().as_posix()
cc = f'"{compiler}" cc'
cxx = f'"{compiler}" c++'
resource = subprocess.run([compiler, "cc", "-print-resource-dir"], stdout=subprocess.PIPE, text=True, check=True).stdout.strip()
compressed = subprocess.run([compiler, "cc", "--target=x86_64-linux-gnu", "-###", "-gz=zstd", "-c", "-xc", os.devnull],
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, check=True).stderr

lit.llvm.llvm_config = SimpleNamespace(use_lld=lambda required: True)
config.ppc_linux_default_ieeelongdouble = False

config.name = "Clang driver"
config.test_format = driver_format.DriverTest(driver_format.read_entries(Path(__file__).with_name("excluded.txt")))
config.test_source_root = str(llvm / "clang/test/Driver")
config.test_exec_root = lit_config.params["work"]
config.excludes = ["Inputs"]
machine = "arm64" if platform.machine().lower() in ("arm64", "aarch64") else "x86_64"
config.target_triple = {"darwin": f"{machine}-apple-darwin{platform.release()}"}.get(sys.platform, "x86_64-unknown-linux-gnu")
config.available_features.update("aarch64-registered-target x86-registered-target webassembly-registered-target crash-recovery static-libs LP64 can-remove-opened-file dev-fd-fs utf8-capable-terminal non-root-user zlib default-pie-on-linux clang-target-64-bits native lld clang".split())
config.available_features.add("target=" + config.target_triple)
config.available_features.add({"darwin": "system-darwin", "win32": "system-windows"}.get(sys.platform, "system-linux"))
if "zstd not enabled" not in compressed:
    config.available_features.add("zstd")
if sys.platform == "darwin" and machine == "arm64":
    config.available_features.add("apple-silicon-mac")
config.environment["PATH"] = os.pathsep.join([str(tools), config.environment["PATH"]])
config.environment["CLANG_NO_DEFAULT_CONFIG"] = "1"
config.environment["TONIC_GLOBAL_CACHE_DIR"] = os.environ.get("TONIC_GLOBAL_CACHE_DIR", config.test_exec_root + "/cache")
mode = f'{cc} --driver-mode='
config.substitutions.extend([
    ("%clang_cc1", f'{cc} -cc1'),
    ("%clang_cpp", f'{mode}cpp'),
    ("%clang_cl", f'{mode}cl'),
    ("%clang_dxc", f'{mode}dxc'),
    ("%clangxx", cxx),
    ("%clang-resource-dir", resource),
    ("%clang(?![-_\\w])", cc),
    ("%resource_dir", resource + "/include"),
    ("%itanium_abi_triple", config.target_triple),
    ("%target_triple", config.target_triple),
    ("%src_include_dir", str(llvm / "clang/include")),
    ("%src_dir", str(llvm / "clang")),
    ("%PATH%", config.environment["PATH"]),
    ("%python", f'"{sys.executable}"'),
    ("%crash_opt", "" if os.name == "nt" else "--crash"),
    ("%errc_ENOENT", "No such file or directory"),
])
