#!/usr/bin/env python3
import shutil
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here / "targets"))
import elf_file

runtime = "libc++_shared.so"


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def check_image(path, shared):
    file = elf_file.read(path)
    require(file.needed.count(runtime) == int(shared), f"{path}: unexpected dependencies {file.needed}")
    require(not any(name.startswith("libunwind") for name in file.needed), f"{path}: shared unwinder")
    leaked = [s.name for s in file.symbols() if s.defined and
              (s.name.startswith(("__cxa_", "_Unwind_")) or (not shared and "__ndk1" in s.name))]
    require(not leaked, f"{path}: exported runtime symbols {leaked}")
    if shared:
        require("$ORIGIN" in file.runpath, f"{path}: missing runtime search path")


def build(tonic, target):
    output = Path("library-" + target)
    output.mkdir(exist_ok=True)
    source = here / "shared-cxx"
    programs = here / "programs"
    option = (source / "option.txt").read_text().strip()

    def link(path, *args):
        subprocess.run([tonic, "c++", "-target", target, "-O2", option, *args, "-o", path], check=True)

    def piece(api, name):
        path = subprocess.check_output([tonic, "c++", "-target", f"{target}.{api}", "-print-file-name=" + name], text=True)
        return Path(path.strip())

    check_image("cxx-" + target, False)
    flags = ["-shared", "-Wl,-z,defs"]
    subprocess.run([tonic, "c++", "-target", target, "-fPIC", "-O2", "-c", source / "library.cpp", "-o", output / "throw.o"], check=True)
    subprocess.run([tonic, "ar", "rcs", output / "libfoo.a", output / "throw.o"], check=True)
    # Only linker arguments supply the archive, with no source or object on the command line.
    archive = ["-Wl,--whole-archive", "-L" + str(output), "-lfoo", "-Wl,--no-whole-archive"]
    subprocess.run([tonic, "c++", "-target", target, "-shared", *archive, "-o", output / "default.so"], check=True)
    link(output / "static.so", *flags, "-static-libstdc++", *archive)
    for path in (output / "default.so", output / "static.so"):
        check_image(path, False)
    link(output / "libthrow.so", *flags, "-Wl,-soname,libthrow.so", "-Xlinker", "--whole-archive",
         "-Xlinker", output / "libfoo.a", "-Xlinker", "--no-whole-archive")
    for path in (output / "default.so", output / "static.so", output / "libthrow.so"):
        require(any(s.defined and s.name == "raise_for_c" for s in elf_file.read(path).symbols()), f"{path}: archive missing")
    link(output / "libcatch.so", *flags, "-fPIC", "-Wl,-soname,libcatch.so", programs / "cxx_shared.cpp", output / "libthrow.so")
    link("cxx-shared-" + target, programs / "use_cxx_shared.cpp", output / "libcatch.so")
    for path in (output / "libthrow.so", output / "libcatch.so", "cxx-shared-" + target):
        check_image(path, True)

    for name in ("libc++.a", "libc++abi.a", "libunwind.a", runtime):
        path = piece(29, name)
        require(path.is_file() and path == piece(37, name), f"{target}: {name} must be built at the minimum API")
    shutil.copyfile(piece(29, runtime), output / runtime)
    file = elf_file.read(output / runtime)
    require(file.soname == runtime and set(file.needed) <= {"libc.so", "libm.so", "libdl.so"},
            f"{target}: unexpected SONAME or dependencies {file.soname} {file.needed}")
    levels = [int.from_bytes(note.desc[:4], "little") for note in file.notes() if note.name == "Android" and note.type == 1]
    require(levels == [29], f"{target}: runtime built at API {levels}")
    exports = {s.name for s in file.symbols() if s.defined}
    for name in ("__cxa_throw", "__dynamic_cast", "__gxx_personality_v0", "_ZNSt6__ndk14coutE", "__emutls_get_address"):
        require(name in exports, f"{target}: missing {name} in {runtime}")
    require(not any(name.startswith(("_Unwind_", "unw_")) for name in exports), f"{target}: exported unwinder")
    require(any(not s.defined and not s.weak and s.name == "__cxa_thread_atexit_impl" for s in file.symbols()),
            f"{target}: missing Bionic thread-local destructor registration")


if __name__ == "__main__":
    build(*sys.argv[1:])
