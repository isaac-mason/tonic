#!/usr/bin/env python3
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TONIC = Path(sys.argv[1]).resolve()
# This SDK has every name of both stubs. Older ones may lack those in tests/*-newer-names.txt.
NAMES_SDK = (26, 5)


def sdk_path(name):
    return subprocess.check_output(["xcrun", "--sdk", name, "--show-sdk-path"], text=True).strip()


def symbols(stub):
    names = []
    kind = None
    for line in stub.read_text().splitlines():
        if line.startswith("    ") and line.endswith(": ["):
            kind = line.strip().split(":")[0]
            if kind not in ("symbols", "weak-symbols", "objc-classes"):
                raise SystemExit(f"{stub}: unknown kind of symbol {kind}")
        elif line.startswith("      "):
            name = re.fullmatch(r"      '([^']+)',?", line)[1]
            if kind == "objc-classes":
                names.extend(["_OBJC_CLASS_$_" + name, "_OBJC_METACLASS_$_" + name])
            else:
                names.append(name)
    if not names:
        raise SystemExit(f"{stub}: no symbols")
    return names


def undefined_names(target, sdk, names):
    Path("names.s").write_text(".data\n" + "".join(f'.quad "{name}"\n' for name in names) +
                               ".text\n.globl _main\n_main:\n ret\n")
    # Test libSystem alone. The builtins archive defines two of the omitted names.
    command = [TONIC, "cc", "-target", target, "-nostdlib", "-lSystem",
               "-Wl,--no-demangle,--error-limit=0", "names.s", "-o", "names"]
    if sdk:
        command.extend(["-isysroot", sdk])
    result = subprocess.run(command, capture_output=True, text=True)
    undefined = set(re.findall(r"undefined symbol: (\S+)", result.stderr))
    if result.returncode != (1 if undefined else 0):
        raise SystemExit(f"{target} {sdk}: {result.stderr[:1000]}")
    return undefined


def check_sdk(platform, sdk, other):
    target = "aarch64-" + platform
    stub = ROOT / "lib/libc/darwin" / f"libSystem.{platform}.tbd"
    kept = symbols(stub)
    omitted = (ROOT / "tools" / f"{platform}-left-out.txt").read_text().splitlines()
    version = json.loads(Path(sdk, "SDKSettings.json").read_text())["Version"]
    newer = set((ROOT / "tests" / f"{platform}-newer-names.txt").read_text().splitlines())
    if tuple(map(int, version.split("."))) >= NAMES_SDK:
        newer = set()
    for root, allowed in (("", set()), (sdk, newer)):
        wrong = undefined_names(target, root, kept) - allowed
        if wrong:
            raise SystemExit(f"{target} {root}: the stub has names that the SDK lacks: {sorted(wrong)[:20]}")
        difference = undefined_names(target, root, omitted) ^ set(omitted)
        if difference:
            raise SystemExit(f"{target} {root}: expected {len(omitted)} missing names, difference {sorted(difference)[:20]}")
    Path("framework.c").write_text("#include <CoreFoundation/CoreFoundation.h>\n"
                                   "int main(void) { return CFAbsoluteTimeGetCurrent() == 0; }\n")
    Path("framework.cpp").write_text("#include <string>\n#include \"framework.c\"\n"
                                     "std::string label = \"CoreFoundation\";\n")
    subprocess.run([TONIC, "c++", "-target", target, "-isysroot", sdk, "framework.cpp",
                    "-framework", "CoreFoundation", "-o", "program"], check=True)
    for flag in ("-isysroot", "--sysroot="):
        command = [TONIC, "cc", "-target", target, "framework.c", "-framework", "CoreFoundation", "-o", "program"]
        subprocess.run([*command, flag + sdk], check=True)
        for wrong in (other, sdk_path("macosx")):
            result = subprocess.run([*command, flag + wrong], capture_output=True, text=True)
            if result.returncode != 1 or len(result.stderr.splitlines()) != 1 or "SDK" not in result.stderr:
                raise SystemExit(f"{target} accepted {wrong} or gave the wrong diagnostic: {result.stderr}")
    print(f"{target} {sdk}: {len(kept)} symbols looked up, {len(newer)} may be missing, {len(omitted)} refused, framework linked")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        os.chdir(directory)
        phone, simulator = sdk_path("iphoneos"), sdk_path("iphonesimulator")
        check_sdk("ios", phone, simulator)
        check_sdk("ios-simulator", simulator, phone)
