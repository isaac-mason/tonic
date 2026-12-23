import ctypes
import os
import pathlib
import platform
import subprocess
import sys
import tempfile

SOURCE = """#include "заголовок.h"
#include <stdio.h>
#include <string.h>
int answer(void);
int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    if (strcmp(TEXT, EXPECTED) != 0) return 1;
    puts("ran");
    return answer() != 42;
}
"""
TEXT = "na\u00efve \u65e5\u672c \U0001f600"
SYSTEMS = {"Windows": "windows-gnu", "Darwin": "macos", "Linux": "linux-musl"}

tonic = pathlib.Path(sys.argv[1]).resolve()
suffix = tonic.suffix
arch = "aarch64" if platform.machine().lower() in ("arm64", "aarch64") else "x86_64"
host = f"{arch}-{SYSTEMS[platform.system()]}"
failures = []


def fail(message):
    failures.append(message)
    print(ascii(f"unicode: {message}"), file=sys.stderr)


def run(label, command, output=None, expected=b""):
    process = subprocess.run([str(word) for word in command], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=environment, cwd=work)
    if process.returncode != 0:
        fail(f"{label}: exit {process.returncode}: {process.stdout[-600:]}")
    elif expected not in process.stdout:
        fail(f"{label}: prints {process.stdout[-600:]}")
    elif output is not None and (not output.is_file() or output.stat().st_size == 0):
        fail(f"{label}: writes no {output.name}")


with tempfile.TemporaryDirectory(prefix="tonic-unicode-") as temporary:
    work = pathlib.Path(temporary).resolve() / "папка \u65e5\u672c \U0001f600"
    out = work / "вывод"
    cache = work / "кэш"
    scratch = work / "врем"
    for directory in (work, out, cache, scratch):
        directory.mkdir()
    environment = dict(os.environ, TONIC_GLOBAL_CACHE_DIR=str(cache))
    environment.update(dict.fromkeys(("TMP", "TEMP", "TMPDIR"), str(scratch)))
    main = work / "главный \u65e5.c"
    library = work / "ответ \u65e5.c"
    literal = "".join(f"\\{byte:03o}" for byte in TEXT.encode())
    main.write_text(SOURCE, encoding="utf-8")
    library.write_text("int answer(void) { return 42; }\n", encoding="utf-8")
    (work / "заголовок.h").write_text(f'#define EXPECTED "{literal}"\n', encoding="utf-8")
    define = f'-DTEXT="{TEXT}"'

    for target in dict.fromkeys((host, "x86_64-linux-musl", "x86_64-windows-gnu", "aarch64-macos")):
        for source in (main, library):
            made = out / f"{source.stem} {target}.o"
            run(f"{target} compile", [tonic, "cc", "-target", target, define, "-c", source, "-o", made], made)
    objects = [out / f"{source.stem} {host}.o" for source in (main, library)]
    archive = out / "архив \u65e5.a"
    run("ar", [tonic, "ar", "rcs", archive, objects[1]], archive)
    run("ranlib", [tonic, "ranlib", archive], archive)
    copied = out / "копия \u65e5.o"
    run("objcopy", [tonic, "objcopy", objects[0], copied], copied)
    program = out / f"программа \u65e5{suffix}"
    run("link", [tonic, "cc", "-target", host, copied, archive, "-o", program], program)
    run("the program", [program], None, b"ran")
    if not any(cache.iterdir()):
        fail("the cache directory is empty")

    response = work / "ответы \u65e5.rsp"
    listed = out / f"из списка \u65e5{suffix}"
    words = ["-target", host, define, main, library, "-o", listed]
    response.write_text("\n".join('"' + str(word).replace("\\", "\\\\").replace('"', '\\"') + '"' for word in words), encoding="utf-8")
    run("a response file", [tonic, "cc", f"@{response}"], listed)
    run("its program", [listed], None, b"ran")

    elf = out / f"{library.stem} x86_64-linux-musl.o"
    for label, linker in (("ld.lld", [tonic, "ld.lld"]), ("ld.lld by name", [tonic.parent / f"ld.lld{suffix}"])):
        linked = out / f"{label} \u65e5.o"
        run(label, [*linker, "-r", elf, "-o", linked], linked)
    coff = out / f"{library.stem} x86_64-windows-gnu.o"
    imports = out / "библиотека \u65e5.lib"
    run("lib", [tonic, "lib", f"/out:{imports}", coff], imports)
    definitions = work / "экспорт \u65e5.def"
    definitions.write_text("LIBRARY a.dll\nEXPORTS\nanswer\n", encoding="utf-8")
    stub = out / "импорт \u65e5.a"
    run("dlltool", [tonic, "dlltool", "-m", "i386:x86-64", "-d", definitions, "-l", stub], stub)

    (work / "данные \u65e5.bin").write_bytes(b"resource bytes")
    script = work / "ресурс \u65e5.rc"
    script.write_text('1 RCDATA "данные \u65e5.bin"\n', encoding="utf-8")
    for kind in ("res", "coff"):
        resource = out / f"ресурс \u65e5.{kind}"
        run(f"rc to {kind}", [tonic, "rc", "/:output-format", kind, "/c65001", "/fo", resource, "--", script], resource)
        if resource.is_file() and b"resource bytes" not in resource.read_bytes():
            fail(f"rc to {kind}: leaves out the data file")
    precompiled = out / "из res \u65e5.coff"
    run("rc from res", [tonic, "rc", "/:output-format", "coff", "/fo", precompiled, "--", out / "ресурс \u65e5.res"], precompiled)

    if platform.system() == "Windows":
        every = out / "все \u65e5.a"
        run("a wildcard", [tonic, "ar", "rcs", every, out / "* x86_64-windows-gnu.o"], every)
        run("the archive from a wildcard", [tonic, "ar", "t", every], None, coff.name.encode())

        short = ctypes.create_unicode_buffer(32768)
        ctypes.windll.kernel32.GetShortPathNameW(str(work), short, 32768)
        if "~" in short.value:
            (work / "plain.c").write_text("int plain;\n", encoding="utf-8")
            made = out / "plain.o"
            run("a source by its short name", [tonic, "cc", "-g", "-c", f"{short.value}\\plain.c", "-o", made], made)
            if made.is_file() and short.value.encode() in made.read_bytes():
                fail("the short name of the working directory stays in the debug information")
        else:
            print("unicode: this drive has no short names")

if not failures:
    print("unicode: passed")
sys.exit(1 if failures else 0)
