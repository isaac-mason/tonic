#!/usr/bin/env python3
import argparse
import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path


CONFIG = {
    "llvm/Config/llvm-config.h": {
        "LLVM_ON_UNIX": "!defined(_WIN32)",
        "HAVE_SYSEXITS_H": "__has_include(<sysexits.h>)",
    },
    "clang/Config/config.h": {
        "CLANG_HAVE_RLIMITS": "__has_include(<sys/resource.h>)",
        "CLANG_HAVE_DLFCN_H": "__has_include(<dlfcn.h>)",
        "CLANG_HAVE_DLADDR": "__has_include(<dlfcn.h>)",
        "HOST_LINK_VERSION": "defined(__APPLE__)",
    },
}


def run(command, action):
    proc = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if proc.returncode:
        sys.stderr.write(proc.stdout)
        raise SystemExit(f"windows-compile: {action} failed")


def configure(tonic, llvm, target, source, build):
    tools = llvm / "bin"
    compiler = {language: f"{tonic};{driver};-target;{target}" for language, driver in (("C", "cc"), ("CXX", "c++"))}
    command = ["cmake", "-S", source, "-B", build, "-G", "Ninja",
               "-DCMAKE_BUILD_TYPE=Release",
               "-DCMAKE_SYSTEM_NAME=Windows",
               f"-DCMAKE_SYSTEM_PROCESSOR={'ARM64' if target.startswith('aarch64') else 'AMD64'}",
               f"-DCMAKE_C_COMPILER={compiler['C']}",
               f"-DCMAKE_CXX_COMPILER={compiler['CXX']}",
               f"-DCMAKE_AR={tools / 'llvm-ar'}",
               f"-DCMAKE_RANLIB={tools / 'llvm-ranlib'}",
               f"-DCMAKE_RC_COMPILER={tools / 'llvm-rc'}",
               "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY",
               "-DCMAKE_LINK_DEPENDS_USE_LINKER=OFF",
               "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
               f"-DCMAKE_PREFIX_PATH={llvm}",
               f"-DCMAKE_FIND_ROOT_PATH={llvm}",
               f"-DLLVM_TABLEGEN={tools / 'llvm-tblgen'}"]
    for package, library in (("ZLIB", "libz.a"), ("zstd", "libzstd.a")):
        command += [f"-D{package}_INCLUDE_DIR={llvm / 'include'}", f"-D{package}_LIBRARY={llvm / 'lib' / library}"]
    run(command, f"configuring for {target}")


def windows_config(llvm, build):
    include = Path(build) / "windows-config"
    for header, conditions in CONFIG.items():
        text = (llvm / "include" / header).read_text()
        for name, condition in conditions.items():
            text = re.sub(rf"^#define {name}\b.*$", lambda line: f"#if {condition}\n{line[0]}\n#endif", text,
                          flags=re.MULTILINE)
        (include / header).parent.mkdir(parents=True)
        (include / header).write_text(text)
    return include


def generate(entries, build):
    build = Path(build).resolve()
    sources = [Path(entry["file"]).resolve() for entry in entries]
    missing = [str(source.relative_to(build)) for source in sources if build in source.parents and not source.exists()]
    run(["cmake", "--build", build, "--target", "ObjcopyOptsTableGen", *missing], "generating sources")


def check(entry, config):
    command = shlex.split(entry["command"])
    target = command.index("-target")
    command[target + 2:target + 2] = ["-I", str(config)]
    output = command.index("-o")
    del command[output:output + 2]
    command.append("-fsyntax-only")
    proc = subprocess.run(command, cwd=entry["directory"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return entry["file"], proc.returncode, proc.stdout


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("tonic", type=Path)
    parser.add_argument("llvm", type=Path)
    parser.add_argument("targets", nargs="*", default=["x86_64-windows-gnu", "aarch64-windows-gnu"])
    parser.add_argument("--file", action="append", default=[], help="only the sources whose path contains this")
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    source = args.source.resolve()
    jobs = int(os.environ.get("TONIC_JOBS") or os.cpu_count() or 4)
    failed = False
    for target in args.targets:
        with tempfile.TemporaryDirectory() as directory:
            configure(args.tonic.resolve(), args.llvm.resolve(), target, source, directory)
            config = windows_config(args.llvm.resolve(), directory)
            entries = [entry for entry in json.loads((Path(directory) / "compile_commands.json").read_text())
                       if "/tonic.dir/" in entry["command"]
                       and (not args.file or any(name in entry["file"] for name in args.file))]
            if not entries:
                raise SystemExit(f"windows-compile: {target}: the tonic target has no matching sources")
            generate(entries, directory)
            with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
                for path, status, log in pool.map(lambda entry: check(entry, config), entries):
                    if status:
                        failed = True
                        print(f"{target} {path} failed\n{log}")
            print(f"{target}: compiled {len(entries)} files", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
