import ctypes
import os
import pathlib
import platform
import shutil
import struct
import subprocess
import sys
import tempfile

MACHINES = {"x86_64-windows-gnu": 0x8664, "aarch64-windows-gnu": 0xAA64}
PROBE = r"""#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
static void hex(const void *data, size_t size) {
    for (size_t i = 0; i < size; i++) printf("%02x", ((const unsigned char *)data)[i]);
    printf("\n");
}
int wmain(int argc, wchar_t **argv) {
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
    _setmode(2, _O_BINARY);
    hex(GetCommandLineW(), wcslen(GetCommandLineW()) * 2);
    printf("%d\n", argc);
    for (int i = 0; i < argc; i++) hex(argv[i], wcslen(argv[i]) * 2);
    unsigned char byte;
    while (fread(&byte, 1, 1, stdin) == 1) printf("%02x", byte);
    fwrite("error\0\xff\r\n", 1, 9, stderr);
    fflush(stdout);
    ExitProcess((UINT)strtoul(getenv("PROBE_STATUS"), NULL, 10));
}
"""
TAILS = ["", " a  b", "\ta", ' "with space"', ' "" x ""', ' "trailing\\\\" y', " a\\\\b\\ c\\", ' "quote \\" inside"',
         ' a"b c"d', ' @"response file.rsp"', " na\u00efve \u65e5\u672c \U0001f600", ' "unterminated', " *.o 100% ^ & | > < %PATH%",
         " " + "x" * 32000]
ARGUMENTS = ["", "with space", "trailing\\", "with space and trailing\\\\", 'quote " inside', 'slash and quote \\"', "\ttab",
             "C:\\Program Files\\x", "@response file.rsp", "na\u00efve \u65e5\u672c \U0001f600", ""]
STATUSES = [0, 1, 42, 255, 259, 0xC0000005, 0xFFFFFFFF]

tonic = pathlib.Path(sys.argv[1]).resolve()
root = pathlib.Path(__file__).resolve().parents[1]
names = (root / "cmake/linker-names.txt").read_text().split()
scanners = sorted(path.stem for path in tonic.parent.glob("clang-scan-deps*.exe"))
failures = []


def expect(label, actual, expected):
    if actual != expected:
        failures.append(label)
        print(ascii(f"linker-wrapper: {label}: {str(actual)[:300]}, expected {str(expected)[:300]}"), file=sys.stderr)


def compile(target, source, output, *options):
    subprocess.run([str(tonic), "cc", "-target", target, "-O2", "-Wall", "-Wextra", "-Werror", *options, str(source), "-o", str(output)],
                   check=True)


def run(program, line, status=0, data=b""):
    return subprocess.run(line, executable=str(program), input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60,
                          env=dict(os.environ, PROBE_STATUS=str(status)))


def move(source, destination):
    subprocess.run([sys.executable, "-B", pathlib.Path(__file__).with_name("move.py"), source, destination], check=True)


def seen(process):
    line, count, *rest = process.stdout.decode("ascii").split("\n")
    text = [bytes.fromhex(value).decode("utf-16-le") for value in (line, *rest[:int(count)])]
    return text[0], text[1:], bytes.fromhex(rest[int(count)])


def pass_through(work):
    target = "aarch64-windows-gnu" if platform.machine().upper() == "ARM64" else "x86_64-windows-gnu"
    with tonic.open("rb") as program:
        image = program.read(4096)
    header = struct.unpack_from("<I", image, 0x3C)[0]
    expect("tonic's stack", struct.unpack_from("<Q", image, header + 24 + 72)[0], 16 << 20)
    (work / "probe.c").write_text(PROBE)
    compile(target, work / "probe.c", work / "probe.exe", "-municode")
    directory = work / "a folder \u00fc \u65e5\u672c"
    directory.mkdir()
    shutil.copy(work / "probe.exe", directory / "tonic.exe")
    for name in names + scanners:
        shutil.copy(tonic.parent / f"{name}.exe", directory)
        wrapper = directory / f"{name}.exe"
        for tail in TAILS:
            for program in (f'"{wrapper}"', name):
                expect(f"{name} after {program}: {tail[:40]!r}", seen(run(wrapper, program + tail))[0], f"tonic {name}{tail}")
        line = subprocess.list2cmdline([str(wrapper), *ARGUMENTS])
        expect(f"{name} arguments", seen(run(wrapper, line))[1], ["tonic", name, *ARGUMENTS])
        for status in STATUSES:
            expect(f"{name} exit {status}", run(wrapper, name, status).returncode, status)
    name = names[0]
    wrapper = directory / f"{name}.exe"
    data = b"a\r\nb\x1a\x00\xff" * 2000
    process = run(wrapper, name, data=data)
    expect("standard input", seen(process)[2], data)
    expect("standard error", process.stderr, b"error\0\xff\r\n")
    upper = directory / f"{name.upper()}.EXE"
    expect("a name in capitals", seen(run(upper, f'"{upper}" a'))[0], f"tonic {name} a")
    short = ctypes.create_unicode_buffer(32768)
    ctypes.windll.kernel32.GetShortPathNameW(str(wrapper), short, 32768)
    if short.value and pathlib.Path(short.value).name.lower() != wrapper.name:
        expect("a short name", seen(run(short.value, f"{short.value} a"))[0], f"tonic {name} a")
    else:
        print("linker-wrapper: this drive has no short names")
    build = work / "a build \u00e9 \u6f22"
    build.mkdir()
    compiler = build / "tonic-c++.exe"
    shutil.copy(wrapper, compiler)
    command = build / "tonic-c++.command"
    for ending in ("\n", "\r\n"):
        command.write_bytes(f"{directory / 'tonic.exe'}{ending}c++ -target {target}{ending}".encode())
        for tail in TAILS + [' "-DTEXT=\\"a & b\\"" -DPERCENT=%PATH%']:
            expect(f"a named command: {tail[:40]!r}", seen(run(compiler, f'"{compiler}"{tail}'))[0], f"tonic c++ -target {target}{tail}")
    for status in STATUSES:
        expect(f"a named command exits {status}", run(compiler, "tonic-c++", status).returncode, status)
    for label, content in (("no command line", b"tonic.exe"), ("no such program", f"{build / 'none.exe'}\nc++\n".encode()), ("not UTF-8", b"\xff\nc++\n")):
        command.write_bytes(content)
        process = run(compiler, "tonic-c++")
        expect(f"a command file with {label}", (process.returncode, b".command" in process.stderr), (1, True))
    move(directory / "tonic.exe", work / "moved.exe")
    process = run(wrapper, name)
    expect("no tonic.exe", (process.returncode, b"tonic.exe" in process.stderr), (1, True))

    response = work / "response file.rsp"
    response.write_text("--version\n")
    for name in names:
        process = subprocess.run([str(tonic.parent / f"{name}.exe"), f"@{response}"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        expect(f"{name} with a response file", (process.returncode, b"LLD" in process.stdout), (0, True))


with tempfile.TemporaryDirectory(prefix="tonic-linker-wrapper-") as temporary:
    work = pathlib.Path(temporary)
    for target, machine in MACHINES.items():
        output = work / f"{target}.exe"
        compile(target, root / "src/linker_wrapper.c", output)
        image = output.read_bytes()
        header = struct.unpack_from("<I", image, 0x3C)[0]
        expect(target, (image[header:header + 4], struct.unpack_from("<H", image, header + 4)[0]), (b"PE\0\0", machine))
    if os.name == "nt":
        pass_through(work)
    else:
        print("linker-wrapper: built only; the wrapper runs on Windows")
if not failures:
    print("linker-wrapper: passed")
sys.exit(1 if failures else 0)
