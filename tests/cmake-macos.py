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


def stamp(path, platform_id=None):
    data = path.read_bytes()
    offset = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        command, size = struct.unpack_from("<2I", data, offset)
        if command == 0x32:
            if platform_id is not None and struct.unpack_from("<I", data, offset + 8)[0] != platform_id:
                return "wrong platform"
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
    if target == "host" and sys.platform == "darwin":
        options.append("-DCMAKE_EXE_LINKER_FLAGS=-Wl,-rpath,@executable_path/../lib")
    run("cmake", "-G", "Ninja", "-S", source, "-B", build, f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake",
        f"-DTONIC_EXECUTABLE={tonic}", *options)
    run("cmake", "--build", build)
    run("cmake", "--install", build, "--prefix", build / "out")
    if target == "host":
        run("ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error")
        if sys.platform == "darwin":
            moved = work / "moved"
            (build / "out").rename(moved)
            shutil.rmtree(build)
            client = moved / "bin/count_SHARED"
            if b"@rpath/libtally_SHARED.dylib\0" not in client.read_bytes():
                return "the installed client does not use @rpath"
            if run(client).strip() != "too many digits: 3":
                return "the moved client gave the wrong count"
        return ""
    for client in (build / "count_SHARED", build / "out/bin/count_SHARED"):
        if b"@rpath/libtally_SHARED.dylib\0" not in client.read_bytes():
            return f"{client} does not use the library's @rpath install name"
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


def stripped(target):
    build = work / f"strip-{target}"
    prefix = work / f"install-{target}"
    source = root / "tests" / "build-systems" / "example"
    options = [] if target == "host" else [f"-DTONIC_TARGET={target}"]
    macos = target.endswith("-macos") or sys.platform == "darwin"
    if macos:
        options.append("-DCMAKE_INSTALL_RPATH=@loader_path/../lib")
    elif sys.platform.startswith("linux"):
        options.append("-DCMAKE_INSTALL_RPATH=$ORIGIN/../lib")
    run("cmake", "-G", "Ninja", "-S", source, "-B", build, f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake",
        f"-DTONIC_EXECUTABLE={tonic}", *options)
    run("cmake", "--build", build)
    output = run("cmake", "--install", build, "--strip", "--prefix", prefix)
    if "error:" in output:
        return output
    suffix = ".exe" if target == "host" and sys.platform == "win32" else ""
    client = prefix / f"bin/count_SHARED{suffix}"
    if macos:
        data = client.read_bytes()
        paths = []
        offset = 32
        for _ in range(struct.unpack_from("<I", data, 16)[0]):
            command, size = struct.unpack_from("<2I", data, offset)
            if command == 0x8000001c:
                start = offset + struct.unpack_from("<I", data, offset + 8)[0]
                paths.append(data[start:offset + size].split(b"\0", 1)[0])
            offset += size
        if paths != [b"@loader_path/../lib"] or build.as_posix().encode() in data or os.fsencode(build) in data:
            return f"the installed program did not replace its build run path: {paths}"
    if not suffix:
        marker = b"tally_is_digit"
        library = "libtally_SHARED.dylib" if macos else "libtally_SHARED.so"
        if marker not in (build / library).read_bytes() or marker in (prefix / "lib" / library).read_bytes():
            return "the installed shared library was not stripped"
    shutil.rmtree(build)
    if target == "host":
        for kind in ("STATIC", "SHARED"):
            if run(prefix / f"bin/count_{kind}{suffix}").strip() != "too many digits: 3":
                return f"the installed {kind} program gave the wrong count"
    return ""


def darwin(target, expected, *options):
    build = work / f"{target}-{expected}"
    run("cmake", "-G", "Ninja", "-S", work, "-B", build, f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake",
        f"-DTONIC_EXECUTABLE={tonic}", f"-DTONIC_TARGET={target}", *options)
    flags = (build / "darwin.txt").read_text()
    if flags != f"{expected} -Wl,-rpath,":
        return f"expected Darwin {expected} with rpath, got '{flags}'"
    if "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0" in options:
        run("cmake", "--build", build)
        for program in ("c", "cxx"):
            path = build / program
            cpu = struct.unpack_from("<I", path.read_bytes(), 4)[0]
            if cpu != (0x100000c if target.startswith("aarch64") else 0x1000007):
                return f"{program} has the wrong CPU type {cpu:#x}"
            found = stamp(path)
            if not found.startswith("minimum 13.0 "):
                return f"{program} is stamped {found}"
    return ""


def import_std(target, version):
    # CMake's experimental opt-in changes even between patch releases.
    if version < (3, 31, 8):
        key = "0e5b6991-d74f-4b3d-a41c-cf096e0b2508"
    elif (4, 0, 0) <= version < (4, 0, 3):
        key = "a9e1cf81-9932-4810-974b-6eccaf14e457"
    elif version < (4, 3, 0):
        key = "d0edc3af-4c50-42ea-a356-e2862fe7a444"
    elif version < (4, 4, 0):
        key = "451f2fe2-a8a2-47c3-bc32-94786d8fc91b"
    else:
        key = "f35a9ac6-8463-4d38-8eec-5d6008153e7d"
    source = work / "import"
    source.mkdir()
    (source / "CMakeLists.txt").write_text("""cmake_minimum_required(VERSION 3.30)
project(standard CXX)
add_executable(import_std import_std.cpp)
target_compile_features(import_std PRIVATE cxx_std_23)
set_property(TARGET import_std PROPERTY CXX_MODULE_STD ON)
""")
    shutil.copy(root / "tests/programs/import_std.cpp", source)
    run("cmake", "-G", "Ninja", "-S", source, "-B", source / "build", f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake",
        f"-DTONIC_EXECUTABLE={tonic}", f"-DTONIC_TARGET={target}", f"-DCMAKE_EXPERIMENTAL_CXX_IMPORT_STD={key}")
    run("cmake", "--build", source / "build")
    found = stamp(source / "build/import_std")
    return "" if found == "minimum 15.0 sdk 15.0" else f"the program is stamped {found}"


def ios(target, sdk, minimum, *options):
    build = work / target
    source = work / "ios"
    command = ["cmake", "-G", "Ninja", "-S", source, "-B", build, f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake",
               f"-DTONIC_EXECUTABLE={tonic}", f"-DTONIC_TARGET={target}", f"-DEXPECT_SDK={sdk}", f"-DEXPECT_MINIMUM={minimum}", *options]
    run(*command)
    run("cmake", "-S", source, "-B", build)
    run("cmake", "--build", build)
    platform_id = 7 if sdk == "iPhoneSimulator" else 2
    for path in (build / "phone.app/phone", build / "libshared.dylib"):
        found = stamp(path, platform_id)
        if not found.startswith(f"minimum {minimum} "):
            return f"{path.name} is stamped {found}"
    return ""


def ios_refuses(option, expected):
    try:
        run("cmake", "-G", "Ninja", "-S", work / "ios", "-B", work / expected, f"-DCMAKE_TOOLCHAIN_FILE={root.as_posix()}/cmake/tonic.cmake",
            f"-DTONIC_EXECUTABLE={tonic}", "-DTONIC_TARGET=aarch64-ios.18.1", option)
    except RuntimeError as error:
        if f"tonic: {expected}" in str(error):
            return ""
        raise
    return f"accepted {option}"


def check_ios():
    (work / "ios").mkdir()
    (work / "ios/CMakeLists.txt").write_text("""cmake_minimum_required(VERSION 3.24)
project(phone C CXX)
if(NOT IOS OR NOT APPLE OR NOT UNIX OR NOT CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "iOS"
   OR NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64" OR NOT CMAKE_OSX_DEPLOYMENT_TARGET VERSION_EQUAL EXPECT_MINIMUM)
    message(FATAL_ERROR "wrong iOS platform")
endif()
include(CheckFunctionExists)
check_function_exists(puts HAVE_PUTS)
check_function_exists(tonic_missing_function MISSING)
if(NOT HAVE_PUTS OR MISSING)
    message(FATAL_ERROR "iOS try_compile does not link")
endif()
find_library(CORE CoreFoundation REQUIRED)
if(NOT CORE MATCHES "/${EXPECT_SDK}[^/]*[.]sdk/")
    message(FATAL_ERROR "wrong framework: ${CORE}")
endif()
add_library(answer STATIC answer.c)
add_library(shared SHARED shared.cpp)
target_link_libraries(shared PRIVATE answer ${CORE})
add_executable(phone phone.c)
target_link_libraries(phone PRIVATE shared)
""")
    (work / "ios/answer.c").write_text("int answer(void) { return 42; }\n")
    (work / "ios/shared.cpp").write_text("""#include <CoreFoundation/CoreFoundation.h>
#include <string>
extern "C" int answer();
extern "C" int count() { return std::to_string(answer()).size() + CFStringGetLength(CFSTR("abc")); }
""")
    (work / "ios/phone.c").write_text("int count(void);\nint main(void) { return count() != 5; }\n")
    for option, message in (("-DCMAKE_OSX_DEPLOYMENT_TARGET=18.0", "CMAKE_OSX_DEPLOYMENT_TARGET"),
                            ("-DCMAKE_OSX_ARCHITECTURES=x86_64", "CMAKE_OSX_ARCHITECTURES"),
                            ("-DCMAKE_OSX_SYSROOT=/missing", "name an iPhoneOS SDK")):
        check(f"iOS refuses {option}", lambda: ios_refuses(option, message))
    for target, sdk in (("aarch64-ios", "iPhoneOS"), ("aarch64-ios-simulator", "iPhoneSimulator")):
        if subprocess.run(["xcrun", "--sdk", sdk.lower(), "--show-sdk-path"], capture_output=True).returncode:
            print(f"{target} not checked: no {sdk} SDK")
            continue
        check(target, lambda: ios(target, sdk, "17.4"))
        check(f"{target}.18.1", lambda: ios(target + ".18.1", sdk, "18.1", f"-DCMAKE_OSX_SYSROOT={sdk.lower()}",
                                           "-DCMAKE_OSX_ARCHITECTURES=arm64"))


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
if(DEFINED PROJECT_VERSION_OVERRIDE)
    set(CMAKE_SYSTEM_VERSION "${PROJECT_VERSION_OVERRIDE}")
endif()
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
    cross = "x86_64-macos" if sys.platform == "darwin" and platform.machine() == "arm64" else "aarch64-macos"
    check("macos.13 cross toolchain", lambda: darwin(cross + ".13", "22"))
    check(f"{cross} toolchain default", lambda: darwin(cross, "24"))
    check(f"{cross} user version", lambda: darwin(cross, "21.2", "-DCMAKE_SYSTEM_VERSION=21.2"))
    check(f"{cross} project version", lambda: darwin(cross, "20.4", "-DPROJECT_VERSION_OVERRIDE=20.4"))
    check(f"{cross} example", lambda: example(cross))
    check(f"{cross} install --strip", lambda: stripped(cross))
    check("host install --strip", lambda: stripped("host"))
    if sys.platform.startswith("linux"):
        check("host example", lambda: example("host"))
        check("x86_64-apple-macosx10.15 toolchain", lambda: darwin("x86_64-apple-macosx10.15", "19"))
        check("arm64-apple-darwin23 toolchain", lambda: darwin("arm64-apple-darwin23", "23"))
    if sys.platform == "darwin":
        check_ios()
        check("moved macOS example", lambda: example("host"))
        check(f"{cross} deployment target", lambda: darwin(cross, "22", "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0"))
        target = ("aarch64" if platform.machine() == "arm64" else "x86_64") + "-macos"
        version = run("cmake", "--version").splitlines()[0]
        print(version)
        release = tuple(map(int, re.search(r"(\d+)\.(\d+)\.(\d+)", version).groups()))
        if (3, 30, 0) <= release < (4, 5, 0):
            check(f"{cross} import std", lambda: import_std(cross, release))
        else:
            print("import std not checked: this test knows the experimental key of CMake 3.30 to 4.4")
        ways = ["toolchain"]
        if release[0] >= 4:
            ways.append("compiler")
        else:
            print("a compiler without tonic.cmake not checked: CMake 3 names an SDK whatever the compiler is")
        for generator in ("Ninja", "Unix Makefiles"):
            for way in ways:
                check(f"{target} {way} {generator}", lambda: project(target, generator, way))
finally:
    shutil.rmtree(work, ignore_errors=True)
sys.exit(failures != 0)
