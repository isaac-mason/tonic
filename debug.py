import pathlib, shutil, subprocess, sys
sys.path.insert(0, "tests/targets")
import vm
tonic, group, image, work = sys.argv[1:]
arch = group.split("-")[1]
work = pathlib.Path(work); here = pathlib.Path.cwd()
for file in pathlib.Path(tonic).parent.rglob("csu/riscv/crt1_s.S"):
    print("replaced", file); shutil.copyfile(here / "lib/libc/freebsd/lib/csu/riscv/crt1_s.S", file)
bundle = work / "bundle"; base = [tonic, "c++", "-target", f"{arch}-freebsd", "-O2", "-std=c++17", "-DEXPECTED_LDBL_MANT_DIG=113"]
shared = "-shared-libstdc++"
def go(directory, *words):
    subprocess.run([*base, *words], cwd=directory, check=True)
LOOP = """#!/bin/sh
sysctl kern.elf64.aslr
for i in $(jot 100); do
    ./NAME > out 2>&1; status=$?
    [ $status != 0 ] && break
done
echo "run $i status $status"; cat out; ls -l
if [ -f NAME.core ]; then
    tar -czf core.tgz NAME.core
    echo "bytes $(stat -f %z core.tgz)"
    dd if=core.tgz of=/dev/vtbd1 bs=1048576 oseek=OFFSET conv=sync
fi
"""
packed = vm.pack
def pack(bundle, wanted, archive):
    packed(bundle, wanted, archive)
    with open(archive, "ab") as file:
        file.truncate(256 << 20)
vm.pack = pack
wanted = []
T = here / "tests/targets"
now = "-Wl,-z,now"
for number, (name, options, debug) in enumerate([("exact", [shared], []), ("static", None, [])]):
    d = bundle / name; d.mkdir(parents=True)
    if options is None:
        go(d, *debug, T / "program.cpp", T / "library.cpp", "-o", name, "-lpthread", "-lm")
    else:
        go(d, *options, "-fPIC", "-shared", T / "library.cpp", "-Wl,-soname,libpartxxs.so", "-o", "libpartxxs.so")
        go(d, *options, *debug, T / "program.cpp", "libpartxxs.so", "-o", name, "-lpthread", "-lm")
        path = subprocess.run([*base, "-print-file-name=libc++_shared.so"], check=True, stdout=subprocess.PIPE, encoding="utf-8").stdout.strip()
        shutil.copy(path, d / "libc++_shared.so")
    loop = d / "loop-shared"; loop.write_text(LOOP.replace("NAME", name).replace("OFFSET", str(64 + 64 * number))); loop.chmod(0o755)
    wanted.append((name, "loop-shared"))
shutil.copytree(bundle, here / "programs")
for key, (status, output, *_) in vm.run(group, pathlib.Path(image).resolve(), bundle, wanted, work / "vm").items():
    print("=====", key[0], status); print(output.decode(errors="replace"))

import re
disk = (work / "vm/programs.tar").read_bytes()
for number, (name, _) in enumerate(wanted):
    (here / "programs" / name / "core.tgz").write_bytes(disk[(64 + 64 * number) << 20:][:64 << 20].rstrip(b"\0") + bytes(8))
