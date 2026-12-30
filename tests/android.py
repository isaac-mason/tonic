#!/usr/bin/env python3
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent / "targets"))
import elf_file


# Each new API must add these symbols, including when a whole node was introduced.
TRANSITIONS = (
    (30, "c", "memfd_create"),
    (30, "c", "pthread_cond_clockwait"),
    (31, "c", "__libc_get_static_tls_bounds"),
    (32, "aaudio", "AAudioStreamBuilder_setChannelMask"),
    (33, "c", "backtrace"),
    (34, "c", "__freadahead"),
    (35, "c", "_Fork"),
    (36, "c", "mseal"),
    (37, "c", "free_sized"),
)

PROGRAM = """
#include <sys/cdefs.h>
#if __ANDROID_NDK__ != 1 || __NDK_MAJOR__ < 30
#error no NDK named
#endif
#include <android/api-level.h>
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window.h>
#include <asm/types.h>
#include <pthread.h>
#include <stdio.h>
#include <vulkan/vulkan.h>
#if __ANDROID_API__ != LEVEL || !defined(__BIONIC__) || __has_include(<private/bionic_asm.h>)
#error wrong sysroot or level
#endif
_Static_assert(sizeof(long double) == 16, "long double");
_Thread_local int tls;
long double add(long double a, long double b) { return a + b; }
int main(void) { return puts("hello") + tls; }
"""


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def image(path, api, shared, padded):
    file = elf_file.read(path)
    require(file.type == 3 and file.interpreter == (None if shared else "/system/bin/linker64"),
            f"{path}: wrong ELF type or interpreter {file.interpreter}")
    require("libc.so" in file.needed and not (set(file.needed) - {"libc.so", "libm.so", "libdl.so"}),
            f"{path}: unexpected dependencies {file.needed}")
    notes = [note for note in file.notes() if note.name == "Android"]
    levels = [int.from_bytes(note.desc[:4], "little") for note in notes if note.type == 1]
    require(levels == [api] and any(note.type == 5 for note in notes) == padded,
            f"{path}: wrong Android notes {notes}")
    phoff, = file.unpack("Q", 32)
    size, count = file.unpack("HH", 54)
    for index in range(count):
        at = phoff + index * size
        if file.unpack("I", at)[0] == 1:
            require(file.unpack("Q", at + 48)[0] >= 16384, f"{path}: PT_LOAD alignment below 16 KB")


def check(tonic, work, target):
    def cc(api, *args, missing=None):
        command = [tonic, "cc", "-target", f"{target}.{api}", *args]
        result = subprocess.run(command, cwd=work, text=True, capture_output=True)
        if missing:
            require(result.returncode and f"undefined symbol: {missing}" in result.stderr,
                    f"{command}: expected missing {missing}, got {result.stderr}")
        else:
            require(result.returncode == 0, f"{command}: {result.stderr}")
        return result.stdout.strip()

    (work / "main.c").write_text(PROGRAM)
    seen = {}
    for api in (29, 30, 29, *range(31, 38)):
        for shared in (False, True):
            output = "part.so" if shared else "main"
            flags = ["-shared", "-fPIC", "-Wl,-z,defs"] if shared else []
            if api == 30:
                flags.append("-fandroid-pad-segment")
            cc(api, "main.c", f"-DLEVEL={api}", "-O2", "-Werror", "-lpthread", "-lrt", *flags, "-o", output)
            image(work / output, api, shared, api == 30)
            data = (work / output).read_bytes()
            require(seen.setdefault((api, output), data) == data, f"{target}: {output} changed on a warm link")
        print(f"{target}.{api} program and shared library built", flush=True)

    for name in ("libc.so", "libcompiler_rt.a", "crtbegin_dynamic.o", "crtbegin_so.o", "crtend_android.o", "crtend_so.o"):
        paths = [Path(cc(api, "-print-file-name=" + name)) for api in (29, 30, 29)]
        require(paths[0] == paths[2] != paths[1] and all(p.is_file() for p in paths), f"{name}: cache paths {paths}")
    for name in ("libpthread.a", "librt.a"):
        path = Path(cc(29, "-print-file-name=" + name))
        require(path.read_bytes() == b"!<arch>\n", f"{name}: expected empty archive")

    for api, library, symbol in TRANSITIONS:
        (work / "call.c").write_text(f"extern void {symbol}(void);\nint main(void) {{ {symbol}(); }}\n")
        flags = ["-fno-builtin", "call.c", "-l" + library, "-o", "call"]
        cc(api - 1, *flags, missing=symbol)
        cc(api, *flags)

    (work / "copy.c").write_text("extern char *optarg; int main(void) { return optarg != 0; }\n")
    result = subprocess.run([tonic, "cc", "-target", target, "-fPIE", "-fdirect-access-external-data", "copy.c"],
                            cwd=work, text=True, capture_output=True)
    require(result.returncode and "optarg" in result.stderr, f"{target}: copy relocation accepted or wrong error {result.stderr}")
    cc(29, "-c", "main.c", "-DLEVEL=29", "-o", "main.o")
    cc(29, "-r", "main.o", "-o", "partial.o")
    require(elf_file.read(work / "partial.o").type == 1, "expected a relocatable link")
    (work / "cleanup.c").write_text("void done(int *value) { *value = 0; }\nvoid go(void);\n"
                                    "void run(void) { int value __attribute__((cleanup(done))) = 1; go(); }\n"
                                    "void go(void) {}\nint main(void) { run(); return 0; }\n")
    for flags in ([], ["-shared-libgcc"], ["-static-libgcc"]):
        for api in (29, 31):
            cc(api, "-O0", "-fexceptions", "cleanup.c", *flags, "-o", "cleanup")
            unwinds = [s for s in elf_file.read(work / "cleanup").symbols() if not s.defined and s.name.startswith("_Unwind_")]
            require(not unwinds, f"{target}.{api} {flags}: the program takes its unwinder from Android")
    (work / "log.c").write_text('#include <android/log.h>\nint main(void) { return __android_log_write(4, "a", "b"); }\n')
    cc(29, "log.c", missing="__android_log_write")
    cc(29, "log.c", "-llog", "-landroid", "-lvulkan", "-o", "log")
    require("liblog.so" in elf_file.read(work / "log").needed, "missing liblog")
    (work / "override.c").write_text("int __android_log_write(int p, const char *t, const char *s) { return p; }\n")
    cc(29, "-shared", "override.c", "-Wl,-soname,liboverride.so", "-o", "liblog.so")
    cc(29, "log.c", "-L.", "-llog", "-o", "override")
    require("liboverride.so" in elf_file.read(work / "override").needed, "user -L was ignored")
    print(f"{target} API boundaries and library search passed", flush=True)


if __name__ == "__main__":
    for arch in ("aarch64", "x86_64"):
        with tempfile.TemporaryDirectory() as directory:
            check(Path(sys.argv[1]).resolve(), Path(directory), arch + "-linux-android")
