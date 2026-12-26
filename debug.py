import pathlib, shutil, subprocess, sys
sys.path.insert(0, "tests/targets")
import vm
tonic, group, image, work = sys.argv[1:]
arch = group.split("-")[1]
work = pathlib.Path(work); here = pathlib.Path.cwd()
bundle = work / "bundle"; base = [tonic, "c++", "-target", f"{arch}-freebsd", "-O2", "-std=c++17", "-DEXPECTED_LDBL_MANT_DIG=113"]
shared = "-shared-libstdc++"
def go(directory, *words):
    subprocess.run([*base, *words], cwd=directory, check=True)
LOOP = """#!/bin/sh
codes=
for i in $(jot 60); do
    ./NAME > out 2>&1; status=$?
    codes="$codes $status"
    if [ $status != 0 ] && [ ! -f first ]; then cp out first; mv NAME.core kept.core 2>/dev/null; fi
    rm -f *.core.[0-9]*
done
echo "codes$codes"
[ -f first ] && cat first
ls
if [ -f kept.core ]; then
    which lldb gdb
    timeout 900 lldb --batch -c kept.core ./NAME -o "bt all" -o "register read" -o "image list" -o "disassemble -c 12 -p"
fi
"""
wanted = []
T = here / "tests/targets"
now = "-Wl,-z,now"
for name, options, debug in [("exact", [shared], []), ("handler", [shared], [here / "debug.cpp"]), ("now", [shared, now], []), ("static", None, [])]:
    d = bundle / name; d.mkdir(parents=True)
    if options is None:
        go(d, *debug, T / "program.cpp", T / "library.cpp", "-o", name, "-lpthread", "-lm")
    else:
        go(d, *options, "-fPIC", "-shared", T / "library.cpp", "-Wl,-soname,libpartxxs.so", "-o", "libpartxxs.so")
        go(d, *options, *debug, T / "program.cpp", "libpartxxs.so", "-o", name, "-lpthread", "-lm")
        path = subprocess.run([*base, "-print-file-name=libc++_shared.so"], check=True, stdout=subprocess.PIPE, encoding="utf-8").stdout.strip()
        shutil.copy(path, d / "libc++_shared.so")
    loop = d / "loop-shared"; loop.write_text(LOOP.replace("NAME", name)); loop.chmod(0o755)
    wanted.append((name, "loop-shared"))
shutil.copytree(bundle, here / "programs")
for key, (status, output, *_) in vm.run(group, pathlib.Path(image).resolve(), bundle, wanted, work / "vm").items():
    print("=====", key[0], status); print(output.decode(errors="replace"))
