#!/usr/bin/env python3
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

TONIC = Path(sys.argv[1]).resolve()
PROGRAMS = Path(__file__).resolve().parent / "programs"
PLATFORMS = {"aarch64-ios": 2, "aarch64-ios-simulator": 7}


def run(*args, refuses=None):
    result = subprocess.run([TONIC, *args], text=True, capture_output=True)
    if refuses:
        diagnostic = result.stderr.partition("\n")[0]
        if result.returncode != 1 or refuses not in diagnostic or "expected iOS" not in diagnostic:
            raise SystemExit(f"{args}: expected a platform refusal mentioning {refuses}, got {result.returncode}\n{result.stderr}")
    elif result.returncode:
        raise SystemExit(f"{args}: exit {result.returncode}\n{result.stderr}")
    return result.stdout.strip()


def image(path, platform, version, shared=False, signed=True):
    data = Path(path).read_bytes()
    magic, cpu, _, kind, count = struct.unpack_from("<5I", data)
    if (magic, cpu, kind) != (0xfeedfacf, 0x100000c, 6 if shared else 2 if signed else 1):
        raise SystemExit(f"{path}: wrong Mach-O header")
    commands = {}
    offset = 32
    for _ in range(count):
        command, size = struct.unpack_from("<II", data, offset)
        commands[command] = offset + 8
        offset += size
    stamp = struct.unpack_from("<II", data, commands[0x32])
    if stamp != (platform, version):
        raise SystemExit(f"{path}: wrong platform or deployment version {stamp}")
    if signed:
        start, size = struct.unpack_from("<II", data, commands[0x1d])
        magic, length, count = struct.unpack_from(">3I", data, start)
        slot, directory = struct.unpack_from(">II", data, start + 12)
        code, _, _, flags = struct.unpack_from(">4I", data, start + directory)
        if magic != 0xfade0cc0 or length > size or not count or slot or code != 0xfade0c02 or not flags & 2:
            raise SystemExit(f"{path}: missing ad-hoc signature")
        if sys.platform == "darwin":
            subprocess.run(["codesign", "--verify", path], check=True)
    return data, commands


def weak_bindings(data, commands):
    # LC_DYLD_INFO_ONLY has a separate weak bind stream. With chained fixups
    # dyld instead looks up imports whose library ordinal is -3.
    if 0x80000022 in commands:
        start, size = struct.unpack_from("<II", data, commands[0x80000022] + 16)
        return data[start:start + size]
    base, _ = struct.unpack_from("<II", data, commands[0x80000034])
    imports, strings, count, form, compression = struct.unpack_from("<5I", data, base + 8)
    if compression or form not in (1, 2, 3):
        raise SystemExit("unknown chained import format")
    size, bits, shift = {1: (4, 8, 9), 2: (8, 8, 9), 3: (16, 16, 32)}[form]
    names = []
    for i in range(count):
        value = struct.unpack_from("<Q" if form == 3 else "<I", data, base + imports + i * size)[0]
        if value & ((1 << bits) - 1) == (1 << bits) - 3:
            start = base + strings + (value >> shift)
            names.append(data[start:data.index(b"\0", start)])
    return b"\0".join(names)


def check_cxx(target, platform):
    Path("use.cpp").write_text("""#include <iostream>
#include <stdexcept>
#include <thread>
thread_local int value;
int main() {
    std::thread t([] { std::cout << ++value; });
    t.join();
    try { throw std::runtime_error("caught"); }
    catch (const std::exception& e) { std::cout << e.what(); }
}
""")
    sources = TONIC.parent / "lib/llvm/libcxx/src"
    run("c++", "-target", target, "-c", sources / "string.cpp", "-I", sources, "-std=c++26",
        "-D_LIBCPP_BUILDING_LIBRARY", "-O3", "-o", "visible.o")
    run("c++", "-target", target, "-O2", "-c", "use.cpp", "-o", "use.o")
    run("ar", "rcs", "visible.a", "visible.o")
    for flags in ([], ["-Wl,-no_fixup_chains"]):
        for visible in (False, True):
            extra = ["-Wl,-force_load,visible.a"] if visible else []
            run("c++", "-target", target, "use.o", *flags, *extra, "-o", "use")
            weak = weak_bindings(*image("use", platform, 0x110400))
            if visible and b"St3__1" not in weak:
                raise SystemExit(f"{target}: missed the visible libc++ in {flags}")
            if not visible and weak:
                raise SystemExit(f"{target}: unexpected weak binds in {flags}: {weak[:200]}")


def check_inputs(target, other):
    cc = ["cc", "-target", target, "main.c", "-o", "program"]
    for flags in ([], ["-flto"]):
        for name, system in (("right", target), ("wrong", other)):
            run("cc", "-target", system, "-Dhelper=" + name, "-c", "helper.c", *flags, "-o", name + ".o")
        run("ar", "rcs", "libmixed.a", "right.o", "wrong.o")
        Path("list").write_text("wrong.o\n")
        for arguments in (["wrong.o"], ["libmixed.a"], ["-L.", "-lmixed"], ["-Wl,-filelist,list"]):
            run(*cc, *arguments, refuses="wrong.o")
        if not flags:
            data, commands = image("right.o", PLATFORMS[target], 0x110400, signed=False)
            unnamed = bytearray(data)
            struct.pack_into("<I", unnamed, commands[0x32] - 8, 0x7e)
            Path("unnamed.o").write_bytes(unnamed)
            run(*cc, "unnamed.o")
            for system, name in ((target, "host"), (other, "wrong-host")):
                run("cc", "-target", system, "-Dhelper=right", "-Wl,-export_dynamic", "main.c", "helper.c", "-o", name)
            bundle = ["cc", "-target", target, "-bundle", "plugin.c", "-o", "plugin"]
            run(*bundle, "-Wl,-bundle_loader,host")
            run(*bundle, "-Wl,-bundle_loader,wrong-host", refuses="wrong-host")
            for embedded in ("wrong.o", "libmixed.a"):
                run(*cc, f"-Wl,-sectcreate,__DATA,__data_file,{embedded}")
        run(*cc, "right.o")


def main():
    Path("main.c").write_text("int main(void) { return 0; }\n")
    Path("helper.c").write_text("int helper(void) { return 1; }\n")
    Path("plugin.c").write_text("int right(void);\nint plugin(void) { return right(); }\n")
    Path("part.cpp").write_text("""#include <stdexcept>
extern "C" int part() {
    try { throw std::runtime_error("caught"); }
    catch (const std::exception& e) { return e.what()[0]; }
}
""")
    archives = {}
    cached = {}
    for target in [*PLATFORMS, *PLATFORMS]:
        platform = PLATFORMS[target]
        for suffix, version in (("", 0x110400), (".18.1", 0x120100)):
            name = target + suffix
            for compiler, source in (("cc", PROGRAMS / "hello.c"), ("c++", PROGRAMS / "cxx.cpp"),
                                     ("cc", PROGRAMS / "library.c"), ("c++", "part.cpp")):
                shared = source in (PROGRAMS / "library.c", "part.cpp")
                flags = ["-shared"] if shared else []
                run(compiler, "-target", name, "-O2", *flags, source, "-o", "output")
                data, _ = image("output", platform, version, shared)
                key = (name, compiler, shared)
                if cached.setdefault(key, data) != data:
                    raise SystemExit(f"{name}: {compiler} output changed with a warm cache")
            for library in ("libcompiler_rt.a", "libc++abi.a", "libc++.a"):
                path = Path(run("cc", "-target", name, "-print-file-name=" + library))
                if not path.is_file() or archives.setdefault((target, library), path) != path:
                    raise SystemExit(f"{name}: expected the same {library} as at 17.4")
        print(f"{target} C and C++ programs and shared libraries built", flush=True)
    if len(set(archives.values())) != len(archives):
        raise SystemExit("device and simulator share a runtime archive")
    for target, other in (tuple(PLATFORMS), tuple(reversed(PLATFORMS))):
        check_inputs(target, other)
        check_cxx(target, PLATFORMS[target])
        print(f"{target} input platforms and weak binds checked", flush=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        previous = Path.cwd()
        try:
            os.chdir(directory)
            main()
        finally:
            os.chdir(previous)
