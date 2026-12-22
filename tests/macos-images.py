import hashlib
import os
import pathlib
import platform
import shutil
import struct
import subprocess
import sys
import tempfile

X86_64 = 0x01000007
ARM64 = 0x0100000C
CPUS = {"x86_64": X86_64, "arm64": ARM64}
TARGETS = {"x86_64-macos": "x86_64", "aarch64-macos": "arm64"}

tonic = os.path.abspath(sys.argv[1])
work = pathlib.Path(tempfile.mkdtemp(prefix="tonic-macos-images-"))
temporary = work / "temporary"
temporary.mkdir()
environment = dict(os.environ, TMPDIR=str(temporary), TMP=str(temporary), TEMP=str(temporary))
failures = []

SOURCES = {
    "main.c": """#include <stdio.h>
int helper(int);
int main(void) { printf("%d\\n", helper(41)); return 0; }
""",
    "helper.c": """int helper(int value) {
    volatile unsigned __int128 wide = (unsigned __int128)(value + 1) << 64;
    volatile unsigned __int128 divisor = (unsigned __int128)1 << 64;
    return (int)(wide / divisor);
}
""",
    "greet.cpp": """#include <iostream>
#include <stdexcept>
int main() {
    try { throw std::runtime_error("caught"); }
    catch (const std::exception &error) { std::cout << error.what() << std::endl; }
}
""",
}


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def run(directory, *arguments, compiler="cc", succeeds=True, path=None):
    variables = dict(environment, PATH=path) if path else environment
    result = subprocess.run([tonic, compiler, *arguments], cwd=directory, env=variables, capture_output=True, text=True)
    text = result.stdout + result.stderr
    require((result.returncode == 0) == succeeds, f"{' '.join(arguments)}: exit {result.returncode}\n{text}")
    require("warning: " not in text or "/compiler-rt/" in text, f"{' '.join(arguments)}: {text}")
    return text


def slices(path):
    data = pathlib.Path(path).read_bytes()
    if data[:4] == b"\xca\xfe\xba\xbe":
        found = {}
        for index in range(struct.unpack_from(">I", data, 4)[0]):
            cpu, _, offset, size, align = struct.unpack_from(">5I", data, 8 + 20 * index)
            require(offset % (1 << align) == 0, f"{path}: slice offset {offset} is not aligned to 2^{align}")
            found[cpu] = data[offset:offset + size]
        return found
    require(data[:4] == b"\xcf\xfa\xed\xfe", f"{path} is not a Mach-O file")
    return {struct.unpack_from("<I", data, 4)[0]: data}


class Image:
    def __init__(self, data):
        self.uuid = None
        self.sections = {}
        self.debug_map = []
        self.symbols = {}
        offset = 32
        for _ in range(struct.unpack_from("<I", data, 16)[0]):
            command, size = struct.unpack_from("<2I", data, offset)
            if command == 0x1B:
                self.uuid = data[offset + 8:offset + 24]
            elif command == 0x19:
                for index in range(struct.unpack_from("<I", data, offset + 64)[0]):
                    section = offset + 72 + 80 * index
                    name = data[section:section + 16].rstrip(b"\0").decode()
                    self.sections[name] = struct.unpack_from("<Q", data, section + 40)[0]
            elif command == 0x2:
                symbols, count, strings, _ = struct.unpack_from("<4I", data, offset + 8)
                for index in range(count):
                    entry, kind, _, _, value = struct.unpack_from("<IBBHQ", data, symbols + 16 * index)
                    name = data[strings + entry:data.index(b"\0", strings + entry)].decode()
                    if kind == 0x66:
                        self.debug_map.append(name)
                    elif not kind & 0xE0 and kind & 0x0E:
                        self.symbols[name] = value
            offset += size


def images(path):
    return {cpu: Image(data) for cpu, data in slices(path).items()}


def dwarf(program):
    return pathlib.Path(f"{program}.dSYM", "Contents", "Resources", "DWARF", pathlib.Path(program).name)


def require_debug_bundle(program, architectures, symbols):
    require(dwarf(program).is_file(), f"{program}: no dSYM")
    built = images(program)
    companion = images(dwarf(program))
    cpus = {CPUS[name] for name in architectures}
    require(set(built) == cpus, f"{program}: holds {set(built)}")
    require(set(companion) == cpus, f"{program}.dSYM: holds {set(companion)}")
    for cpu in cpus:
        require(built[cpu].uuid and built[cpu].uuid == companion[cpu].uuid, f"{program}: UUID differs from its dSYM")
        require(companion[cpu].sections.get("__debug_info", 0) > 0, f"{program}.dSYM: no __debug_info")
        require(companion[cpu].sections.get("__debug_line", 0) > 0, f"{program}.dSYM: no __debug_line")
        require(not any(str(temporary) in name for name in built[cpu].debug_map), f"{program}: names temporary files")
        for symbol in symbols:
            require(built[cpu].symbols[symbol] == companion[cpu].symbols[symbol], f"{program}: {symbol} moved")


def execute(program, expected):
    if platform.system() != "Darwin":
        return
    subprocess.run(["codesign", "--verify", "--all-architectures", str(program)], check=True)
    for cpu in slices(program):
        name = "x86_64" if cpu == X86_64 else "arm64"
        probe = subprocess.run(["arch", f"-{name}", "/usr/bin/true"], capture_output=True)
        if probe.returncode == 0:
            output = subprocess.run(["arch", f"-{name}", str(program)], check=True, capture_output=True, text=True).stdout
            require(output == expected, f"{program} ({name}) printed {output!r}")


def digests(directory):
    return {
        str(path.relative_to(directory)): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in sorted(directory.rglob("*"))
        if path.is_file() and path.suffix not in (".c", ".cpp")
    }


def one_step(directory):
    for target, name in TARGETS.items():
        run(directory, "-target", target, "-g", "main.c", "helper.c", "-o", f"one-{name}")
        program = directory / f"one-{name}"
        require_debug_bundle(program, [name], ["_main", "_helper"])
        contents = dwarf(program).read_bytes()
        require(b"main.c" in contents and b"helper.c" in contents, f"{program}.dSYM names no sources")
        execute(program, "42\n")


def one_step_library(directory):
    run(directory, "-target", "aarch64-macos", "-g", "-shared", "helper.c", "-o", "libhelper.dylib")
    require_debug_bundle(directory / "libhelper.dylib", ["arm64"], ["_helper"])


def one_step_lto(directory):
    for mode in ("full", "thin"):
        run(directory, "-target", "aarch64-macos", "-g", "-O1", f"-flto={mode}", "main.c", "helper.c", "-o", f"lto-{mode}")
        require_debug_bundle(directory / f"lto-{mode}", ["arm64"], ["_main"])
        execute(directory / f"lto-{mode}", "42\n")


def dsym_directory(directory):
    run(directory, "-target", "aarch64-macos", "-g", "-dsym-dir", "symbols", "main.c", "helper.c", "-o", "placed")
    require((directory / "symbols" / "placed.dSYM" / "Contents" / "Resources" / "DWARF" / "placed").is_file(), "-dsym-dir is ignored")


def two_steps(directory):
    run(directory, "-target", "aarch64-macos", "-g", "-c", "main.c", "helper.c")
    run(directory, "-target", "aarch64-macos", "main.o", "helper.o", "-o", "two")
    require(len(images(directory / "two")[ARM64].debug_map) == 2, "a link of objects lost its debug map")
    require(not dwarf(directory / "two").exists(), "a link of objects made a dSYM")


def source_with_debug_object(directory):
    run(directory, "-target", "aarch64-macos", "-g", "-c", "helper.c")
    run(directory, "-target", "aarch64-macos", "main.c", "helper.o", "-o", "mixed")
    names = images(directory / "mixed")[ARM64].debug_map
    require(len(names) == 1 and names[0].endswith("helper.o"), f"the object's debug map is {names}")


def universal_program(directory):
    for target in TARGETS:
        program = directory / f"universal-{target}"
        run(directory, "-target", target, "-arch", "arm64", "-arch", "x86_64", "-g", "main.c", "helper.c", "-o", program.name)
        require_debug_bundle(program, CPUS, ["_main", "_helper"])
        execute(program, "42\n")


def universal_cxx(directory):
    run(directory, "-target", "aarch64-macos", "-arch", "arm64", "-arch", "x86_64", "greet.cpp", "-o", "greet", compiler="c++")
    require(set(slices(directory / "greet")) == {X86_64, ARM64}, "greet is not universal")
    execute(directory / "greet", "caught\n")


def universal_objects(directory):
    flags = ["-target", "aarch64-macos", "-arch", "arm64", "-arch", "x86_64"]
    run(directory, *flags, "-c", "main.c", "helper.c")
    for name in ("main.o", "helper.o"):
        require(set(slices(directory / name)) == {X86_64, ARM64}, f"{name} is not universal")
    run(directory, *flags, "main.o", "helper.o", "-o", "linked")
    require(set(slices(directory / "linked")) == {X86_64, ARM64}, "linked is not universal")
    execute(directory / "linked", "42\n")


def universal_bitcode(directory):
    flags = ["-target", "aarch64-macos", "-arch", "arm64", "-arch", "x86_64", "-flto"]
    run(directory, *flags, "-c", "main.c", "helper.c")
    run(directory, *flags, "main.o", "helper.o", "-o", "linked")
    require(set(slices(directory / "linked")) == {X86_64, ARM64}, "linked is not universal")
    execute(directory / "linked", "42\n")


def universal_host_lipo(directory):
    host = directory / "host"
    host.mkdir()
    called = directory / "called"
    if os.name == "nt":
        (host / "lipo.bat").write_text(f'@echo called> "{called}"\n')
    else:
        (host / "lipo").write_text(f'#!/bin/sh\necho called > "{called}"\n')
        (host / "lipo").chmod(0o755)
    flags = ["-target", "aarch64-macos", "-arch", "arm64", "-arch", "x86_64"]
    path = f"{host}{os.pathsep}{environment['PATH']}"
    for arguments, output in ((["-c", "main.c"], "main.o"), (["main.c", "helper.c", "-o", "linked"], "linked")):
        run(directory, *flags, *arguments, path=path)
        require(not called.exists(), f"{output}: the host's lipo ran")
        require(set(slices(directory / output)) == {X86_64, ARM64}, f"{output} is not universal")


def one_architecture(directory):
    for target, own in TARGETS.items():
        for name, cpu in CPUS.items():
            program = directory / f"{own}-{name}"
            run(directory, "-target", target, "-arch", name, "main.c", "helper.c", "-o", program.name)
            require(set(slices(program)) == {cpu}, f"-target {target} -arch {name} made {set(slices(program))}")
            execute(program, "42\n")


def unsupported_architecture(directory):
    for name in ("x86_64h", "arm64e"):
        text = run(directory, "-target", "aarch64-macos", "-arch", "arm64", "-arch", name, "main.c", "helper.c", "-o", "refused", succeeds=False)
        require(f"unsupported architecture '-arch {name}'" in text, text)
        require(not (directory / "refused").exists(), "a refused link left an output")


def repeatable(directory):
    results = []
    for copy in ("first", "second"):
        place = directory / copy
        place.mkdir()
        for name, text in SOURCES.items():
            (place / name).write_text(text, newline="\n")
        run(place, "-target", "aarch64-macos", "-g", "main.c", "helper.c", "-o", "thin")
        run(place, "-target", "aarch64-macos", "-arch", "arm64", "-arch", "x86_64", "-g", "main.c", "helper.c", "-o", "fat")
        results.append(digests(place))
    require(any("DWARF" in name for name in results[0]), "no dSYM to compare")
    require(results[0] == results[1], f"two builds differ: {results}")
    for name, digest in results[0].items():
        print(f"macos-images {name.replace(os.sep, '/')} {digest}")


CASES = (one_step, one_step_library, one_step_lto, dsym_directory, two_steps, source_with_debug_object, universal_program,
         universal_cxx, universal_objects, universal_bitcode, universal_host_lipo, one_architecture, unsupported_architecture, repeatable)
selected = set(sys.argv[2:])
unknown = selected - {case.__name__ for case in CASES}
if unknown:
    sys.exit(f"macos-images: unknown cases {', '.join(sorted(unknown))}")

for case in CASES:
    if selected and case.__name__ not in selected:
        continue
    directory = work / case.__name__
    directory.mkdir()
    for name, text in SOURCES.items():
        (directory / name).write_text(text, newline="\n")
    try:
        case(directory)
        left = [path.name for path in temporary.iterdir()]
        require(not left or case is unsupported_architecture, f"temporary files left: {left}")
        print(f"ok: {case.__name__}")
    except (AssertionError, KeyError, OSError, subprocess.CalledProcessError) as error:
        failures.append(case.__name__)
        print(f"FAIL: {case.__name__}: {error}", file=sys.stderr)
    finally:
        for path in temporary.iterdir():
            shutil.rmtree(path) if path.is_dir() else path.unlink()

shutil.rmtree(work)
if failures:
    sys.exit(f"macos-images: failed {', '.join(failures)}")
print("macos images passed")
