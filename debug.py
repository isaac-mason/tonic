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
(work / "t").mkdir(parents=True)
(work / "t" / "hello.cpp").write_text('#include <iostream>\nint main(){std::cout << "hello " << 42 << std::endl;}\n')
(work / "t" / "throw.cpp").write_text('#include <stdexcept>\n#include <cstdio>\nint main(){try{throw std::runtime_error("x");}catch(std::exception&e){std::puts(e.what());}}\n')
wanted = []
T = here / "tests/targets"
for name, library, program, sources in [
    ("hello-shared", None, [shared], [work / "t/hello.cpp"]),
    ("throw-shared", None, [shared], [work / "t/throw.cpp"]),
    ("throw-now-shared", None, [shared, "-Wl,-z,now"], [work / "t/throw.cpp"]),
    ("full-shared", [shared], [shared], [T / "program.cpp"]),
    ("full-now-shared", [shared, "-Wl,-z,now"], [shared, "-Wl,-z,now"], [T / "program.cpp"]),
    ("full-private", [], [], [T / "program.cpp"]),
]:
    d = bundle / name; d.mkdir(parents=True)
    extra = []
    if library is not None:
        go(d, *library, "-fPIC", "-shared", T / "library.cpp", "-Wl,-soname,libpartxxs.so", "-o", "libpartxxs.so")
        extra = ["libpartxxs.so"]
    go(d, *program, here / "debug.cpp", *sources, *extra, "-o", name, "-lpthread", "-lm")
    if shared in program:
        path = subprocess.run([*base, "-print-file-name=libc++_shared.so"], check=True, stdout=subprocess.PIPE, encoding="utf-8").stdout.strip()
        shutil.copy(path, d / "libc++_shared.so")
    wanted.append((name, name))
shutil.copytree(bundle, here / "programs")
for key, (status, output, *_) in vm.run(group, pathlib.Path(image).resolve(), bundle, wanted, work / "vm").items():
    print("=====", key[0], status); print(output.decode(errors="replace"))
