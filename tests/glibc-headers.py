#!/usr/bin/env python3
import concurrent.futures
import os
import re
import subprocess
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

TONIC = str(Path(sys.argv[1]).resolve())
INCLUDE = Path(TONIC).parent / "lib/libc/include"
ARCHES = ("x86_64", "aarch64")
LANGUAGES = {"c": ["cc", "-x", "c", "-std=gnu2y"], "c++": ["c++", "-x", "c++", "-std=gnu++23"]}
LIBRARIES = "-lm -lpthread -lrt -ldl -lresolv -lutil".split()
INTERNAL_HEADERS = re.compile(r"^(bits|gnu|finclude|asm|linux)/")
REFUSAL = re.compile(r'#\s*error "\S+ did not exist before glibc 2\.(\d+)"')
UNUSABLE_HEADERS = {
    "x86_64": ("regexp.h", "sys/cachectl.h", "sys/elf.h", "sys/vm86.h"),
    "aarch64": ("regexp.h", "sys/cachectl.h", "sys/io.h", "sys/vm86.h"),
}
PLACE = re.compile(r"(?:(/[^:<>,]*|<[^:<>,]*>):|line:)(\d+):\d+")
DECLARATION = re.compile(r"^(?:\| )?[|`]-(?:Function|Var)Decl 0x[0-9a-f]+ .*? ([A-Za-z_]\w*) '[^']*'(?::'[^']*')?(.*)$")
LABEL = re.compile(r"AsmLabelAttr 0x[0-9a-f]+ .*\"([^\"]*)\"")


def run(*command):
    return subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", errors="replace")


def supported_versions():
    refused = run(TONIC, "cc", "-target", "x86_64-linux-gnu.9.99", "-c", "-x", "c", os.devnull, "-o", os.devnull).stderr
    newest = re.search(r"2\.2\.5 to 2\.(\d+)", refused)
    if not newest:
        raise SystemExit(f"glibc-headers: tonic does not name its versions: {refused}")
    return [f"2.{minor}" for minor in range(17, int(newest[1]) + 1)]


def public_headers(arch, version):
    folder = INCLUDE / "generic-glibc"
    for path in sorted(folder.rglob("*.h")):
        name = path.relative_to(folder).as_posix()
        since = REFUSAL.search(path.read_text())
        if not INTERNAL_HEADERS.match(name) and name not in UNUSABLE_HEADERS[arch] and not (since and int(version[2:]) < int(since[1])):
            yield name


def declarations(work, target, language):
    result = run(TONIC, *LANGUAGES[language], "-target", target, "-O2", "-w", "-ferror-limit=0", "-D_GNU_SOURCE", "-D_FORTIFY_SOURCE=3",
                 "-D__STDC_WANT_IEC_60559_TYPES_EXT__", "-D__STDC_WANT_IEC_60559_EXT__", "-fsyntax-only", "-Xclang", "-ast-dump",
                 str(work / f"{target}.c"))
    if result.returncode:
        raise SystemExit(f"glibc-headers: {target}: the {language} headers do not compile:\n{result.stderr[:2000]}")
    found, file, place, last = {}, "", "", None
    for text in result.stdout.split("\n"):
        declaration = DECLARATION.match(text)
        begins = True
        for path, number in PLACE.findall(text):
            file = path or file
            if file.startswith("/") and (begins or not declaration):
                place, begins = f"{file.partition('/include/')[2]}:{number}", False
        if declaration:
            last = declaration[1] if " extern" in declaration[2] and not place.startswith(":") else None
            if last:
                found[last] = (last, place)
        elif re.match(r"(?:\| )?[|`]-", text) and "Attr 0x" not in text and "ParmVarDecl" not in text:
            last = None
        elif last and "AsmLabelAttr" in text:
            label = LABEL.search(text)
            if label:
                found[last] = (label[1], found[last][1])
    if len(found) < 1000:
        raise SystemExit(f"glibc-headers: {target}: only {len(found)} declarations: {result.stderr[-500:]}")
    return found


def undefined(work, target, symbols):
    source = work / f"{target}.s"
    source.write_text(".data\n" + "".join(f".quad {symbol}\n" for symbol in sorted(symbols)) + ".text\n.globl main\nmain:\n")
    result = run(TONIC, "cc", "-target", target, str(source), *LIBRARIES, "--unwindlib=none", "-Wl,--error-limit=0", "-o", str(work / f"{target}.out"))
    missing = set(re.findall(r"undefined symbol: (\S+)", result.stderr))
    if result.returncode and not missing:
        raise SystemExit(f"glibc-headers: {target}: {result.stderr[-500:]}")
    return missing


def main():
    with tempfile.TemporaryDirectory(prefix="tonic-glibc-headers-") as directory, \
            concurrent.futures.ThreadPoolExecutor(int(os.environ.get("TONIC_JOBS", "4"))) as pool:
        work = Path(directory)
        targets = [(arch, version, f"{arch}-linux-gnu.{version}") for arch in ARCHES for version in supported_versions()]
        for arch, version, target in targets:
            (work / f"{target}.c").write_text("".join(f"#include <{name}>\n" for name in public_headers(arch, version)))
        parsed = {(target, language): pool.submit(declarations, work, target, language)
                  for _, _, target in targets for language in LANGUAGES}
        declared = {key: future.result() for key, future in parsed.items()}
        symbols = {symbol for found in declared.values() for symbol, _ in found.values()}
        linked = {target: pool.submit(undefined, work, target, symbols) for _, _, target in targets}
        missing = {target: future.result() for target, future in linked.items()}
    rows, places = defaultdict(lambda: defaultdict(list)), {}
    for arch in ARCHES:
        here = [(version, target) for other, version, target in targets if other == arch]
        never = set.intersection(*(missing[target] for _, target in here))
        for version, target in here:
            lacks = missing[target] - never
            for language in LANGUAGES:
                for name, (symbol, place) in declared[target, language].items():
                    if symbol in lacks and version not in rows[name][arch]:
                        rows[name][arch].append(version)
                        places.setdefault(name, place)
    rows = {name: found for name, found in rows.items() if any(found.values())}
    for name, found in sorted(rows.items(), key=lambda row: (places[row[0]].split(":")[0], row[0])):
        print(places[name], name, *(f"{arch}:{lacking[0]}-{lacking[-1]}" for arch, lacking in found.items() if lacking))
    print(f"glibc-headers: {len(rows)} names are declared for a glibc that lacks them")
    return 1 if rows else 0


sys.exit(main())
