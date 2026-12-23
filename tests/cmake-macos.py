import os
import pathlib
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parent.parent
tonic = pathlib.Path(sys.argv[1]).resolve().as_posix()
work = pathlib.Path(tempfile.mkdtemp(prefix="tonic-cmake-macos-")).resolve()
environment = {name: value for name, value in os.environ.items()
               if name not in ("SDKROOT", "MACOSX_DEPLOYMENT_TARGET", "CMAKE_OSX_SYSROOT", "CC", "CXX", "CFLAGS", "CXXFLAGS", "LDFLAGS")}
failures = 0


def run(*command, **variables):
    result = subprocess.run([str(word) for word in command], cwd=work, env=dict(environment, **variables), text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(f"{' '.join(map(str, command))}: exit {result.returncode}\n{result.stdout}")
    return result.stdout


def stamp(path):
    data = path.read_bytes()
    offset = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        command, size = struct.unpack_from("<2I", data, offset)
        if command == 0x32:
            return " ".join(f"{name} {version >> 16}.{version >> 8 & 255}"
                            for name, version in zip(("minimum", "sdk"), struct.unpack_from("<2I", data, offset + 12)))
        offset += size
    return "none"


def check(name, test):
    global failures
    try:
        problem = test()
    except RuntimeError as error:
        problem = str(error)
    if problem:
        failures += 1
    print(f"{name}: {problem or 'passed'}", flush=True)


def finds_own_sdk(target):
    output = run(tonic, "cc", "-target", target, "-E", "availability.c")
    if not re.search(r'^# 1 "[^"]*/usr/include/AvailabilityMacros\.h"', output, re.M):
        return "CMake does not see that the compiler has an SDK"
    return ""


def direct(target):
    run(tonic, "cc", "-target", target, "main.c", "-o", "direct")
    found = stamp(work / "direct")
    return "" if found == "minimum 15.0 sdk 15.0" else f"the program is stamped {found}"


def example(target):
    build = work / f"example-{target}"
    source = root / "tests" / "build-systems" / "example"
    options = [] if target == "host" else [f"-DTONIC_TARGET={target}"]
    run("cmake", "-G", "Ninja", "-S", source, "-B", build, f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake",
        f"-DTONIC_EXECUTABLE={tonic}", *options)
    run("cmake", "--build", build)
    run("cmake", "--install", build, "--prefix", build / "out")
    if target == "host":
        run("ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error")
        return ""
    library = build / "out/lib/libtally_SHARED.dylib"
    data = library.read_bytes()
    if os.fsencode(build) in data:
        return "installed library contains the build directory"
    offset = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        command, size = struct.unpack_from("<2I", data, offset)
        if command == 0xd:
            start = offset + struct.unpack_from("<I", data, offset + 8)[0]
            name = data[start:offset + size].split(b"\0", 1)[0]
            return "" if name == b"@rpath/libtally_SHARED.dylib" else f"installed library names itself {name!r}"
        offset += size
    return "installed library has no LC_ID_DYLIB"


def darwin(target, expected, *options):
    build = work / f"{target}-{expected}"
    run("cmake", "-G", "Ninja", "-S", work, "-B", build, f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake",
        f"-DTONIC_EXECUTABLE={tonic}", f"-DTONIC_TARGET={target}", *options)
    flags = (build / "darwin.txt").read_text()
    if flags != f"{expected} -Wl,-rpath,":
        return f"expected Darwin {expected} with rpath, got '{flags}'"
    return ""


def project(target, generator, way):
    build = work / f"{target}-{way}-{generator.replace(' ', '-')}"
    if way == "toolchain":
        options = [f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake", f"-DTONIC_EXECUTABLE={tonic}", f"-DTONIC_TARGET={target}"]
        variables = {}
    else:
        options = []
        variables = {"CC": f"{tonic} cc -target {target}", "CXX": f"{tonic} c++ -target {target}"}
    run("cmake", "-G", generator, "-S", work, "-B", build, "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", *options, **variables)
    output = run("cmake", "--build", build, "--verbose", **variables)
    if "isysroot" in output or "isysroot" in (build / "compile_commands.json").read_text():
        return "CMake names an SDK that the user did not"
    for program in ("c", "cxx"):
        found = stamp(build / program)
        if found != "minimum 15.0 sdk 15.0":
            return f"the {program} program is stamped {found}"
    return ""


(work / "availability.c").write_text("#include <AvailabilityMacros.h>\n")
(work / "main.c").write_text("#include <stdio.h>\nint main(void) { return puts(\"c\") < 0; }\n")
(work / "main.cpp").write_text("#include <iostream>\nint main() { std::cout << \"c++\\n\"; }\n")
(work / "CMakeLists.txt").write_text("""cmake_minimum_required(VERSION 3.24)
project(stamp C CXX)
file(WRITE "${CMAKE_BINARY_DIR}/darwin.txt" "${CMAKE_SYSTEM_VERSION} ${CMAKE_SHARED_LIBRARY_RUNTIME_C_FLAG}")
add_executable(c main.c)
add_executable(cxx main.cpp)
""")
try:
    for arch in ("aarch64", "x86_64"):
        target = f"{arch}-macos"
        check(f"{target} headers", lambda: finds_own_sdk(target))
        check(f"{target} program", lambda: direct(target))
    if sys.platform.startswith("linux"):
        check("host example", lambda: example("host"))
        check("aarch64-macos example", lambda: example("aarch64-macos"))
        check("aarch64-macos.13 toolchain", lambda: darwin("aarch64-macos.13", "22"))
        check("aarch64-macos toolchain", lambda: darwin("aarch64-macos", "24"))
        check("x86_64-apple-macosx10.15 toolchain", lambda: darwin("x86_64-apple-macosx10.15", "19"))
        check("arm64-apple-darwin23 toolchain", lambda: darwin("arm64-apple-darwin23", "23"))
        check("aarch64-macos user version", lambda: darwin("aarch64-macos", "21.2", "-DCMAKE_SYSTEM_VERSION=21.2"))
    if sys.platform == "darwin":
        target = ("aarch64" if platform.machine() == "arm64" else "x86_64") + "-macos"
        version = run("cmake", "--version").splitlines()[0]
        print(version)
        ways = ["toolchain"]
        if int(re.search(r"(\d+)\.", version)[1]) >= 4:
            ways.append("compiler")
        else:
            print("a compiler without tonic.cmake not checked: CMake 3 names an SDK whatever the compiler is")
        for generator in ("Ninja", "Unix Makefiles"):
            for way in ways:
                check(f"{target} {way} {generator}", lambda: project(target, generator, way))
finally:
    shutil.rmtree(work, ignore_errors=True)
sys.exit(failures != 0)
