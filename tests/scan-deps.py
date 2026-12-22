import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

TARGETS = ["x86_64-linux-gnu", "x86_64-linux-gnu.2.28", "aarch64-linux-gnu", "x86_64-linux-musl", "aarch64-linux-musl",
           "x86_64-macos", "aarch64-macos", "x86_64-windows-gnu", "aarch64-windows-gnu"]
CXX = """#include <vector>
#include <cstdlib>
#if defined(__GLIBC__) && __GLIBC_MINOR__ == 28
import old_glibc;
#endif
import first;
int main() { return std::vector<int>().size(); }
"""
C = "#include <stdlib.h>\nint main(void) { return EXIT_SUCCESS; }\n"

tonic = pathlib.Path(sys.argv[1]).resolve()
suffix = tonic.suffix
scanner = tonic.parent / f"clang-scan-deps{suffix}"
library = (tonic.parent / "lib").resolve()
failures = 0


def fail(message):
    global failures
    failures += 1
    print(ascii(f"scan-deps: {message}")[1:-1], file=sys.stderr)


def expect(label, actual, expected):
    if actual != expected:
        fail(f"{label}: {str(actual)[:300]}, expected {str(expected)[:300]}")


def run(*command):
    return subprocess.run([str(word) for word in command], stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8")


def dependencies(path):
    if not path.exists():
        return None
    text = path.read_text(encoding="utf-8").replace("\\\n", " ").replace("\\\r\n", " ")
    words = re.findall(r"(?:\\[ #]|[^\s])+", text.split(": ", 1)[1])
    files = {pathlib.Path(re.sub(r"\\([ #])", r"\1", word)).resolve() for word in words}
    path.unlink()
    return files


def scan(label, arguments, requires, command=None):
    process = run(*(command or [scanner]), *arguments)
    if process.returncode:
        fail(f"{label}: {process.stderr[:300]}")
        return None
    rule = json.loads(process.stdout)["rules"][0]
    expect(f"{label}: the output", rule["primary-output"], "scanned.o")
    expect(f"{label}: the imports", [module["logical-name"] for module in rule.get("requires", [])], requires)
    return dependencies(pathlib.Path("scanned.d"))


def compare(label, compiler, source, requires):
    process = run(tonic, *compiler, "-E", "-MD", "-MF", "compiled.d", "-o", "compiled.i", source)
    if process.returncode:
        fail(f"{label}: the compiler fails: {process.stderr[:300]}")
        return
    named = dependencies(pathlib.Path("compiled.d"))
    entered = re.findall(r'^# 1 "([^<][^"]*)"', pathlib.Path("compiled.i").read_text(encoding="utf-8"), re.MULTILINE)
    entered = {pathlib.Path(json.loads(f'"{path}"')).resolve() for path in entered}
    options = [*compiler, "-c", "-o", "scanned.o", "-MT", "scanned.ddi", "-MD", "-MF", "scanned.d", source]
    scanned = scan(label, ["-format=p1689", "--", tonic, *options], requires)
    if scanned is None:
        return
    expect(f"{label}: files only the compiler reads", sorted(map(str, entered - scanned)), [])
    expect(f"{label}: files only the scanner reads", sorted(map(str, scanned - named)), [])
    own = pathlib.Path(source).resolve()
    expect(f"{label}: files outside tonic", sorted(str(file) for file in scanned if file != own and library not in file.parents), [])


version = re.search(r"clang version (\d+\.\d+)\.", run(tonic, "--version").stdout)[1]
expect("the names beside tonic", sorted(path.name for path in tonic.parent.glob("clang-scan-deps*")),
       sorted([f"clang-scan-deps{suffix}", f"clang-scan-deps-{version}{suffix}"]))
if scanner.exists():
    with tempfile.TemporaryDirectory(prefix="tonic-scan-deps-") as work:
        os.chdir(work)
        os.mkdir("host")
        for name in ("vector", "stdlib.h"):
            pathlib.Path("host", name).write_text("#error a header of the host\n")
        for name in ("CPATH", "CPLUS_INCLUDE_PATH", "C_INCLUDE_PATH"):
            os.environ[name] = os.path.join(work, "host")
        pathlib.Path("main.cpp").write_text(CXX)
        pathlib.Path("main.c").write_text(C)
        for target in TARGETS:
            requires = ["old_glibc", "first"] if target.endswith(".2.28") else ["first"]
            compare(f"{target} C++", ["c++", "-target", target, "-std=c++20"], "main.cpp", requires)
            compare(f"{target} C", ["cc", "-target", target], "main.c", [])
        compare("the host", ["c++", "-std=c++20"], "main.cpp", ["first"])
        compare("c++ -x c", ["c++", "-target", "aarch64-macos", "-x", "c"], "main.c", [])

        options = ["-target", "x86_64-linux-musl", "-std=c++20", "-c", "main.cpp", "-o", "scanned.o"]
        pathlib.Path("options.rsp").write_text(" ".join(options))
        pathlib.Path("all.rsp").write_text(" ".join(["-format=p1689", "--", "tonic", "c++", *options]))
        versioned = tonic.parent / f"clang-scan-deps-{version}{suffix}"
        scan("a response file of the compiler", ["-format=p1689", "--", tonic, "c++", "@options.rsp"], ["first"])
        scan("a response file of the scanner", ["@all.rsp"], ["first"])
        scan("the versioned name", ["-format=p1689", "--", tonic, "c++", *options], ["first"], [versioned])
        scan("tonic clang-scan-deps", ["-format=p1689", "--", tonic, "c++", *options], ["first"], [tonic, "clang-scan-deps"])
        scan("a compiler named clang++", ["-format=p1689", "--", "clang++", *options], ["first"])

        pathlib.Path("missing.cpp").write_text("#include <missing.h>\n")
        process = run(scanner, "-format=p1689", "--", tonic, "c++", "-target", "x86_64-linux-musl", "-c", "missing.cpp", "-o", "scanned.o")
        expect("a missing header", (process.returncode != 0, "'missing.h' file not found" in process.stderr), (True, True))
        os.chdir(tonic.parent)
if failures == 0:
    print("scan-deps: passed")
sys.exit(1 if failures else 0)
