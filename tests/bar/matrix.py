import hashlib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROGRAMS = HERE.parent / "programs"


def targets():
    for row in (HERE / "targets.txt").read_text().splitlines():
        name, *minimum = row.split()
        yield name, tuple(map(int, minimum[0].split("."))) if minimum else None


def versions():
    data = (HERE.parents[1] / "lib/libc/glibc/abilists").read_bytes()
    offset = 1
    for _ in range(data[0]):
        offset = data.index(b"\0", offset) + 1
    count = data[offset]
    for index in range(count):
        start = offset + 1 + 3 * index
        yield tuple(data[start:start + 3])


def run(command):
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        return result.stdout.decode(errors="replace")[:512].strip() or f"exit {result.returncode}"
    return ""


def build(tonic, name, source, out, *flags):
    out.unlink(missing_ok=True)
    compiler = "c++" if source.suffix == ".cpp" else "cc"
    error = run([tonic, compiler, "-target", name, "-O2", *flags, source, "-o", out])
    if error or not out.exists():
        return {"error": error or "missing output"}
    return {"sha256": hashlib.sha256(out.read_bytes()).hexdigest()}


def check_tools(tonic, directory):
    directory.mkdir(exist_ok=True)
    os.chdir(directory)
    Path("unit.c").write_text("int entry(void) { return 0; }\n")
    Path("unit.cpp").write_text("int square(int n) { return n*n; }\n")
    Path("unit.def").write_text("LIBRARY probe.dll\nEXPORTS\nentry\n")
    Path("unit.rc").write_text("1 RCDATA { 42 }\n")
    for target, obj in [("x86_64-windows-gnu", "win.obj"), ("x86_64-macos", "darwin.o"), ("wasm32-freestanding", "wasm.o")]:
        build(tonic, target, Path("unit.c"), Path(obj), "-c")
    tools = [
        ("cc -target x86_64-linux-musl -c -g unit.c -o unit.o", "unit.o"),
        ("c++ -target x86_64-linux-musl -c unit.cpp -o cxx.o", "cxx.o"),
        ("ld.lld -r unit.o -o linked.o", "linked.o"),
        ("ld64.lld -arch x86_64 -platform_version macos 11.0 11.0 -e _entry darwin.o -o linked", "linked"),
        ("lld-link /dll /noentry win.obj /out:probe.dll", "probe.dll"),
        ("wasm-ld --no-entry --export=entry wasm.o -o linked.wasm", "linked.wasm"),
        ("ar rc unit.a unit.o", "unit.a"),
        ("ranlib unit.a", "unit.a"),
        ("objcopy unit.o copy.o", "copy.o"),
        ("rc /fo unit.res unit.rc", "unit.res"),
        ("dlltool -m i386:x86-64 -d unit.def -l probe.a", "probe.a"),
        ("lib /out:unit.lib win.obj", "unit.lib"),
        ("clang-scan-deps -format=p1689 -o unit.ddi -- tonic c++ -target x86_64-linux-musl -c unit.cpp -o cxx.o", "unit.ddi"),
    ]
    results = {}
    for command, output in tools:
        tool, *args = command.split()
        dest = Path(output)
        if tool != "ranlib":
            dest.unlink(missing_ok=True)
        error = run([tonic, tool, *args])
        if not dest.is_file() or not dest.stat().st_size:
            error = error or "missing output"
        results[tool] = error
    return results


def cache_probe(tonic, work):
    def snapshot(root):
        return {f.relative_to(root): f.stat().st_mtime_ns for f in root.rglob("*")
                if f.is_file() and f.suffix in (".a", ".o", ".so", ".dylib", ".dll", ".lib")}

    with tempfile.TemporaryDirectory(dir=work) as cache:
        os.environ["TONIC_GLOBAL_CACHE_DIR"] = cache
        command = [tonic, "c++", "-target", "x86_64-linux-musl", PROGRAMS / "cxx.cpp", "-o", work / "cache-test"]
        cold = run(command)
        files = snapshot(Path(cache))
        warm = run(command)
        after = snapshot(Path(cache))
        del os.environ["TONIC_GLOBAL_CACHE_DIR"]
        return {"cold": cold, "warm": warm, "pieces": len(files),
                "reused": sum(after.get(f) == mtime for f, mtime in files.items()) if not cold and not warm else 0}


def main():
    tonic, work, results = (Path(arg).absolute() for arg in sys.argv[1:])
    work.mkdir(parents=True, exist_ok=True)
    cached = {}
    for line in (results / "programs.txt").read_text().splitlines():
        name, test, *hashes = line.split()
        cached.setdefault(name, {})[test] = {"sha256": hashes}
    output = work.parent / "programs"
    output.mkdir(exist_ok=True)
    matrix, glibc = {}, {}
    c = work / "freestanding.c"
    cpp = work / "freestanding.cpp"
    c.write_text("unsigned add(unsigned a, unsigned b) { return a+b; }\n")
    cpp.write_text("template<class T> T twice(T n) { return n+n; }\nint f(int n) { return twice(n); }\n")
    abi_versions = list(versions())
    for name, minimum in targets():
        rows = matrix[name] = {}
        if name.startswith("wasm") and name.endswith("-freestanding"):
            rows["wasm"] = cached.get(name, {}).get("wasm", {"error": "missing linked wasm programs"})
        elif name.endswith("-freestanding"):
            for file in (c, cpp):
                rows[file.suffix] = build(tonic, name, file, work / "unit.o", "-ffreestanding", "-c")
        else:
            for test, file, flags in [("hello", "hello.c", []), ("threads", "threads.c", []),
                                      ("cxx", "cxx.cpp", []), ("debug", "hello.c", ["-g"])]:
                if name == "wasm32-wasi-musl" and test in ("threads", "cxx"):
                    continue
                program = "hello-debug" if test == "debug" else test
                suffix = ".exe" if "windows" in name else ""
                exe = output / f"{program}-{name}{suffix}"
                if test in cached.get(name, {}):
                    expected = cached[name][test]["sha256"]
                    if exe.is_file() and [hashlib.sha256(exe.read_bytes()).hexdigest()] == expected:
                        rows[test] = cached[name][test]
                    else:
                        rows[test] = {"error": "missing or stale program"}
                else:
                    rows[test] = build(tonic, name, PROGRAMS / file, exe, *flags)
        if minimum:
            for version in abi_versions:
                if version < minimum:
                    continue
                target = name + "." + ".".join(map(str, version))
                glibc[target] = build(tonic, target, PROGRAMS / "hello.c", work / "hello")
    pieces = [str(f.relative_to(tonic.parent)) for f in (tonic.parent / "lib").glob("*-*/**/*")
              if f.is_file() and f.suffix in (".a", ".o", ".so", ".dylib", ".dll", ".lib")]
    cache = cache_probe(tonic, work)
    tools = check_tools(tonic, work / "tools")
    report = {"targets": matrix, "glibc": glibc, "cache": cache, "tools": tools, "prebuilt": sorted(pieces)}
    (results / "matrix.json").write_text(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
