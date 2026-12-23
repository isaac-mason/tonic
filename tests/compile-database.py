#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import tempfile

tonic = os.path.abspath(sys.argv[1])
failures = []


def run(arguments):
    return subprocess.run(arguments, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")


def read(path):
    with open(path, encoding="utf-8") as stream:
        return json.loads("[" + stream.read().rstrip().rstrip(",") + "]")


def contents(path):
    with open(path, "rb") as stream:
        return stream.read()


def check(label, command, options, expected, source="main.c", kind="c"):
    if os.path.exists("record.json"):
        os.remove("record.json")
    built = run([tonic, command, *options, "-MJ", "record.json", "-MD", "-c", source, "-o", "main.o"])
    if built.returncode or not os.path.exists("record.json"):
        failures.append(f"{label}: no record: {built.stdout[:300]}")
        return
    original = contents("main.o")
    records = read("record.json")
    if len(records) != 1:
        failures.append(f"{label}: {len(records)} records")
        return
    record = records[0]
    arguments = record["arguments"]
    if not os.path.samefile(record["directory"], os.getcwd()) or record["file"] != source or record["output"] != "main.o":
        failures.append(f"{label}: wrong names: {record}")
    if not os.path.samefile(arguments[0], tonic):
        failures.append(f"{label}: wrong program {arguments[0]}")
    wanted = [command, "-x" + kind, source, "-o", "main.o", *expected, "-c"]
    if arguments[1:-1] != wanted or not arguments[-1].startswith("--target="):
        failures.append(f"{label}: recorded {arguments[1:]}, expected {wanted} and a target")
        return
    os.remove("main.o")
    again = run(arguments)
    if again.returncode or not os.path.exists("main.o") or contents("main.o") != original:
        failures.append(f"{label}: the recorded command does not build the same object: {again.stdout[:300]}")


with tempfile.TemporaryDirectory() as work:
    os.chdir(work)
    with open("main.c", "w", encoding="utf-8") as stream:
        stream.write("#include <stdlib.h>\n#ifdef __GLIBC_MINOR__\nint minor = __GLIBC_MINOR__;\n#endif\n#ifdef _WIN32_WINNT\nint version = _WIN32_WINNT;\n#endif\nint main(void) { return VALUE; }\n")
    with open("main.cpp", "w", encoding="utf-8") as stream:
        stream.write("#include <string>\nstd::string text;\nint main() { return VALUE; }\n")

    define = ["-D", "VALUE=0"]
    check("host", "cc", ["-DVALUE=0"], define)
    check("host C++", "c++", ["-DVALUE=0", "-std=c++20"], define + ["-std=c++20"], "main.cpp", "c++")
    for target in ["x86_64-linux-gnu.2.28", "aarch64-linux-gnu", "x86_64-linux-musl", "x86_64-windows-gnu", "x86_64-windows.win7-gnu", "aarch64-macos", "x86_64-macos.13.0"]:
        check(target, "cc", ["-target", target, "-DVALUE=0", "-O2"], ["--target=" + target] + define + ["-O2"])
    check("minimum version", "cc", ["-target", "aarch64-macos", "-mmacosx-version-min=12", "-DVALUE=0"], ["--target=aarch64-macos", "-mmacos-version-min=12"] + define)

    with open("arguments.rsp", "w", encoding="utf-8") as stream:
        stream.write("-DVALUE=0 -Wall")
    check("response file", "cc", ["@arguments.rsp"], define + ["-Wall"])

    os.remove("record.json")
    for _ in range(2):
        run([tonic, "cc", "-DVALUE=0", "-fsyntax-only", "-MJ", "record.json", "main.c", "-xc++", "main.cpp"])
    records = read("record.json") if os.path.exists("record.json") else []
    if [record["file"] for record in records] != ["main.c", "main.cpp"] * 2 or any("output" in record or "-o" in record["arguments"] for record in records):
        failures.append(f"two sources, run twice: {records}")

    os.remove("record.json")
    run([tonic, "cc", "-DVALUE=0", "-c", "main.c", "-MJ", "record.json", "-###"])
    if os.path.exists("record.json"):
        failures.append("-### writes a record")

    failed = run([tonic, "cc", "-DVALUE=0", "-c", "main.c", "-MJ", "missing/record.json"])
    if failed.returncode == 0 or "compilation database 'missing/record.json' could not be opened" not in failed.stdout:
        failures.append(f"unwritable record: {failed.returncode}: {failed.stdout[:300]}")

    run([tonic, "cc", "-DVALUE=0", "-c", "main.c", "-o", "main.o", "-gen-cdb-fragment-path", "fragments"])
    names = os.listdir("fragments") if os.path.isdir("fragments") else []
    if len(names) != 1 or not names[0].startswith("main.c."):
        failures.append(f"fragments: {names}")
    elif read(os.path.join("fragments", names[0]))[0]["arguments"][1:-1] != ["cc", "-xc", "main.c", "-o", "main.o", *define, "-c"]:
        failures.append(f"fragment: {read(os.path.join('fragments', names[0]))}")
    os.chdir(os.path.dirname(tonic))

for failure in failures:
    print("compile-database:", failure, file=sys.stderr)
if failures:
    sys.exit(1)
print("compile database passed")
