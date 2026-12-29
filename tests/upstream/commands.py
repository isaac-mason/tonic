#!/usr/bin/env python3
import argparse
import concurrent.futures
import fnmatch
import os
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
EXE = ".exe" if os.name == "nt" else ""

TRIPLES = {
    "aarch64-linux-android": "aarch64-unknown-linux-android29",
    "x86_64-linux-android": "x86_64-unknown-linux-android29",
    "x86_64-macos": "x86_64-apple-macos",
    "aarch64-macos": "arm64-apple-macos",
    "aarch64-macos.13": "arm64-apple-macos13",
    "x86_64-linux-gnu.2.28": "x86_64-linux-gnu",
    "x86_64-linux-none": "x86_64-unknown-linux-unknown",
    "wasm32-freestanding": "wasm32-unknown-unknown",
    "wasm64-freestanding": "wasm64-unknown-unknown",
}

MACOS_DEFAULT = "15.0"
LINKER_VERSION = "1115"

HOST_VARIABLES = """
    SDKROOT CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH OBJCPLUS_INCLUDE_PATH LIBRARY_PATH COMPILER_PATH
    GCC_EXEC_PREFIX CCC_OVERRIDE_OPTIONS MACOSX_DEPLOYMENT_TARGET IPHONEOS_DEPLOYMENT_TARGET CC_PRINT_OPTIONS
    CC_PRINT_HEADERS CC_LOG_DIAGNOSTICS
""".split()

STUB = """--- !tapi-tbd
tbd-version: 4
targets: [ x86_64-macos, arm64-macos ]
install-name: {0}
exports:
  - targets: [ x86_64-macos, arm64-macos ]
    symbols: [ {1} ]
...
"""

SOURCES = {
    "a.c": "int main(void) { return 0; }\n",
    "a.cpp": "int main() { return 0; }\n",
    "a.m": "int main(void) { return 0; }\n",
    "a.mm": "int main() { return 0; }\n",
    "a.i": "int main(void) { return 0; }\n",
    "a.s": ".globl main\nmain:\n",
    "a.S": "#define NAME main\n.globl NAME\nNAME:\n",
    "a.txt": "int main(void) { return 0; }\n",
    "b.c": "int other(void) { return 0; }\n",
    "start.c": "void _start(void) { for (;;) {} }\n",
    "pre.h": "int declared(void);\n",
    "flags.rsp": "-O2 -DFROM_FILE=1 -Iinc\n",
    "exports.txt": "_main\n",
    "inc/elf.h": "",
    "sys/elf.h": "",
    "sdk/usr/include/extra.h": "",
    "sdk/usr/lib/libSystem.tbd": STUB.format("/usr/lib/libSystem.B.dylib", "dyld_stub_binder"),
    "sdk/usr/lib/libextra.tbd": STUB.format("/usr/lib/libextra.dylib", "_extra"),
    "sdk/System/Library/Frameworks/Sample.framework/Sample.tbd":
        STUB.format("/System/Library/Frameworks/Sample.framework/Sample", "_sample"),
}

ACTIONS = """
    -emit-obj -S -E -emit-llvm -emit-llvm-bc -fsyntax-only -emit-pch -Eonly -emit-module-interface -analyze
""".split()
CC1_VALUES = "-target-feature -mllvm".split()
CC1_IGNORED = """
    -main-file-name -resource-dir -fdebug-compilation-dir -fcoverage-compilation-dir -target-linker-version -dumpdir
    -dwarf-debug-producer
""".split()
SEARCH_GROUPS = [
    ["-iquote"],
    ["-I", "-F"],
    ["-isystem", "-iframework", "-c-isystem", "-cxx-isystem", "-iwithsysroot"],
    ["-internal-isystem", "-internal-externc-isystem", "-internal-iframework"],
    ["-idirafter"],
]
SEARCH_OPTIONS = [option for group in SEARCH_GROUPS for option in group]

LINK_VALUES = """
    -m -o --subsystem -force_load -dynamic-linker -z -L -l -T -rpath -soname -h -arch -syslibroot -mllvm -framework -install_name -e -u
    -current_version -compatibility_version -undefined -exported_symbols_list -Map -object_path_lto -lto_library
    -weak_framework -rpath-link --entry --defsym --version-script -bundle_loader -y
""".split()
LINK_IGNORED = "-Bdynamic --as-needed --no-as-needed --start-group --end-group --push-state --pop-state".split()
LINK_MODES = {
    "-shared": "shared", "--shared": "shared", "-dylib": "shared", "-dll": "shared", "-bundle": "bundle",
    "-r": "relocatable", "-static": "static", "-Bstatic": "static", "-pie": "pie",
}

ROLES = {
    "libc": """c m pthread dl rt util resolv ld System musl mingw32 mingwex moldname msvcrt ucrt c_nonshared c_pic
               pthread_nonshared""",
    "builtins": "gcc compiler_rt",
    "unwinder": "gcc_s gcc_eh unwind",
    "c++": "stdc++ c++ c++abi supc++",
}
ROLES = {name: role for role, names in ROLES.items() for name in names.split()}


class Compiler:
    def __init__(self, path):
        self.path = Path(path).resolve()

    def run(self, arguments, directory, environment):
        command = [str(self.path), *arguments]
        proc = subprocess.run(command, cwd=directory, env=environment, stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace")
        return proc.returncode, proc.stderr


class Paths:
    def __init__(self, directory, roots):
        self.directory = str(directory)
        self.roots = [str(root) for root in roots]

    def place(self, path):
        path = path.replace("\\", "/")
        directory = self.directory.replace("\\", "/")
        if path == directory or path.startswith(directory + "/"):
            return path[len(directory) + 1:] or "."
        if any(path.startswith(root.replace("\\", "/")) for root in self.roots):
            return "<own>"
        if not os.path.isabs(path):
            return path
        return "host:" + path

    def shorten(self, text):
        if "/" not in text and "\\" not in text:
            return text
        option, equals, path = text.partition("=")
        if equals and os.path.isabs(path.split("=")[0]):
            return option + "=" + self.place(path)
        return self.place(text) if os.path.isabs(text) else text


def options_of(arguments, valued):
    result = []
    index = 0
    while index < len(arguments):
        option = arguments[index]
        index += 1
        if not option.startswith("-") or option == "-":
            result.append(("", option))
            continue
        if option == "-platform_version":
            result.append((option, arguments[index:index + 3]))
            index += 3
            continue
        if valued(option, arguments, index):
            result.append((option, arguments[index]))
            index += 1
            continue
        for prefix in ("-L", "-l", "-D", "-U", "-I"):
            if option.startswith(prefix) and len(option) > 2 and option[2] != "=":
                result.append((prefix, option[2:]))
                break
        else:
            result.append((option, None))
    return result


def cc1_takes_value(option, arguments, index):
    if index >= len(arguments):
        return False
    return option in CC1_VALUES or not arguments[index].startswith("-")


def link_takes_value(option, arguments, index):
    return option in LINK_VALUES and index < len(arguments)


def triple_facts(text):
    arch, vendor, system, *environment = text.split("-") + [""]
    system = system.replace("macosx", "macos")
    name = system.rstrip("0123456789.")
    arch = {"arm64": "aarch64"}.get(arch, arch)
    return "-".join(filter(None, [arch, vendor, name, *environment])), system[len(name):] or "none"


def search_kind(option, path, place):
    if place.startswith("host:") or place != "<own>" and not option.startswith("-internal-"):
        return place
    path = path.replace("\\", "/")
    if re.search(r"c\+\+|g\+\+|/libcxx(abi)?/", path):
        return "<c++>"
    if re.search(r"/compiler-rt/include$|/lib(/clang/\d+)?/include$", path):
        return "<builtin>"
    if place != "<own>":
        return place
    if path.endswith("/usr/local/include"):
        return "<local>"
    return "<frameworks>" if option == "-internal-iframework" else "<libc>"


def collapse(items):
    return [item for index, item in enumerate(items) if index == 0 or items[index - 1] != item]


def compile_facts(arguments, paths):
    options = options_of(arguments, cc1_takes_value)
    values = {}
    for option, value in options:
        values[option] = value
    facts = {}
    facts["action"] = next((action for action in ACTIONS if action in values), "none")
    facts["language"] = values.get("-x") or "none"
    facts["triple"], facts["minimum-os"] = triple_facts(values["-triple"])
    facts["cpu"] = f"{values.get('-target-cpu')}/{values.get('-tune-cpu')}"
    facts["features"] = {value for option, value in options if option == "-target-feature"}
    facts["pic"] = f"{values.get('-mrelocation-model')}/{values.get('-pic-level', 0)}"
    facts["pic"] += "/pie" if "-pic-is-pie" in values else ""
    level = next((option.split("=")[1] for option in values if option.startswith("-debug-info-kind=")), "none")
    dwarf = next((option.split("=")[1] for option in values if option.startswith("-dwarf-version=")), "none")
    facts["debug"] = f"{level}/{dwarf}"
    facts["optimize"] = next((option for option in values if re.fullmatch(r"-O\w*", option)), "none")
    facts["defines"] = [option + value for option, value in options if option in ("-D", "-U")]
    facts["sysroot"] = paths.place(values["-isysroot"]) if "-isysroot" in values else "<own>"

    search = []
    for group in SEARCH_GROUPS:
        search += [search_kind(option, value, paths.place(value)) for option, value in options if option in group]
    seen = []
    for item in search:
        if item not in seen or not item.startswith("<"):
            seen.append(item)
    facts["includes"] = seen

    known = [*ACTIONS, *CC1_IGNORED, *SEARCH_OPTIONS, "-x", "-triple", "-target-cpu", "-tune-cpu", "-target-feature",
             "-mrelocation-model", "-pic-level", "-pic-is-pie", "-D", "-U", "-isysroot", "-o", "", facts["optimize"]]
    flags = set()
    for option, value in options:
        name = option.split("=")[0]
        if option in known or name in CC1_IGNORED or name in ("-debug-info-kind", "-dwarf-version"):
            continue
        if name == "-fdebug-prefix-map":
            option = name
        flags.add(paths.shorten(option) + ("" if value is None else "," + paths.shorten(value)))
    facts["flags"] = flags
    facts["inputs"] = [paths.shorten(value) for option, value in options if option == ""]
    return facts


def temporary_name(path):
    return re.sub(r"-[0-9a-f]{6}(\.\w+)$", r"\1", re.split(r"[/\\]", path)[-1])


def user_inputs(arguments):
    items = []
    index = 0
    while index < len(arguments):
        argument = arguments[index]
        index += 1
        if argument in ("-l", "-framework"):
            items.append(argument + arguments[index])
            index += 1
        elif argument == "-Xlinker":
            items.append(arguments[index])
            index += 1
        elif argument.startswith("-Wl,"):
            items += argument.split(",")[1:]
        elif argument in ("-o", "-x", "-I", "-L", "-D", "-isystem", "-iquote", "-isysroot", "-include", "-arch", "-u",
                          "-current_version", "-compatibility_version", "-install_name", "-exported_symbols_list",
                          "-undefined", "-target", "-F", "-z", "-e", "-T", "-MF"):
            index += 1
        elif argument.startswith("-l") or not argument.startswith("-"):
            items.append(re.sub(r"\.(c|cpp|m|mm|s|S|i|txt)$", ".o", argument))
    return items


def library_role(path):
    name = re.split(r"[/\\]", path)[-1]
    name = re.sub(r"\.(a|lib|tbd|dylib|so(\.\d+)*)$", "", name)
    name = name.removeprefix("lib").removesuffix(".dll")
    if name.startswith("api-ms-win-crt-") or name.startswith("ucrt"):
        return "libc"
    if name.startswith("clang_rt."):
        kind = re.sub(r"(_osx_dynamic|-x86_64|-aarch64|\.x86_64|\.aarch64|_osx)$", "", name[len("clang_rt."):])
        return "builtins" if kind.startswith("builtins") or kind == "osx" else kind
    return ROLES.get(name, name)


STARTUP = re.compile(r"(crt|[SMgr]crt|rcrt|dllcrt|gcrt)[\w-]*\.o$")


def link_facts(arguments, row_arguments, paths):
    options = options_of(arguments, link_takes_value)
    wanted = user_inputs(row_arguments)
    facts = {"loader": "none", "output": "none", "minimum-os": "none", "sdk-version": "none", "entry": "none",
             "sysroot": "<own>"}
    modes = set()
    startup, defaults, inputs, phases, search, rpaths = set(), set(), [], [], [], []
    flags = set()
    for option, value in options:
        if option in LINK_MODES and option not in wanted:
            modes.add(LINK_MODES[option])
        elif option in LINK_IGNORED and option not in wanted:
            continue
        elif option == "-dynamic-linker":
            facts["loader"] = value
        elif option == "-o":
            facts["output"] = value
        elif option == "-platform_version":
            facts["minimum-os"], facts["sdk-version"] = value[1:]
        elif option == "-syslibroot":
            facts["sysroot"] = paths.place(value)
        elif option.startswith("--sysroot="):
            facts["sysroot"] = paths.place(option.partition("=")[2])
        elif option == "-L":
            place = paths.place(value)
            if place != "<own>":
                search.append(place)
        elif option == "-rpath":
            rpaths.append(paths.place(value))
        elif option in ("", "-l", "-framework") or option in wanted:
            path = value or ""
            name = option + path if option else paths.place(path)
            if option == "" and re.search(r"-[0-9a-f]{6}\.\w+$", path):
                name = temporary_name(path)
            if name in wanted:
                wanted.remove(name)
                inputs.append(name)
                phases.append("inputs")
            elif option == "" and STARTUP.search(path):
                name = re.split(r"[/\\]", path)[-1]
                if re.match(r"crt(begin|end|i|n)", name):
                    startup.add(name)
                else:
                    facts["entry"] = name
                    phases.append("entry")
            else:
                defaults.add(library_role(path))
                phases.append("defaults")
        else:
            text = paths.shorten(option)
            flags.add(text if value is None else text + "," + paths.shorten(value))
    if {"static", "pie"} <= modes:
        modes = modes - {"static", "pie"} | {"static-pie"}
    facts["mode"] = "+".join(sorted(modes)) or "dynamic"
    facts["startup"] = startup
    facts["defaults"] = defaults
    facts["inputs"] = inputs
    facts["placement"] = collapse(phases)
    facts["search"] = search
    facts["rpath"] = rpaths
    facts["flags"] = flags
    return facts


def printed_jobs(log):
    jobs = []
    for line in log.splitlines():
        if not re.match(r' "', line):
            continue
        words = shlex.split(line)
        name = re.split(r"[/\\]", words[0])[-1].removesuffix(".exe")
        if words[1:2] in (["-cc1"], ["-cc1as"]):
            jobs.append((words[1][1:], words[2:]))
        elif name in ("ld.lld", "ld64.lld", "wasm-ld"):
            jobs.append(("link", words[1:]))
        elif name == "tonic" and words[1] in ("ld.lld", "ld64.lld", "wasm-ld"):
            jobs.append(("link", words[2:]))
        elif name == "tonic":
            jobs.append(("link", words[1:]))
        else:
            jobs.append((name, words[1:]))
    return jobs


def diagnostics(log):
    found = set()
    for line in log.splitlines():
        match = re.match(r"(?:clang(?:\+\+)?(?:-\d+)?|tonic)(?:\.exe)?: ((?:fatal )?(?:error|warning): .*)", line)
        if match:
            found.add(re.sub(r" \[-W[^]]*\]$", "", match[1]))
        elif line.startswith("tonic: "):
            found.add("error: " + line[len("tonic: "):])
    return found


def without_first(arguments, words):
    for index in range(len(arguments) - len(words) + 1):
        if words and arguments[index:index + len(words)] == words:
            return arguments[:index] + arguments[index + len(words):]
    return arguments


def name_host_glibc(facts, version):
    own = f"-D__GLIBC_MINOR__={version}"
    return {key: ["-D__GLIBC_MINOR__=<host>" if item == own else item for item in value] if key[1] == "defines" else value
            for key, value in facts.items()}


def observe(status, log, row_arguments, paths, host_link=()):
    jobs = [(name, without_first(arguments, list(host_link)) if name == "link" else arguments)
            for name, arguments in printed_jobs(log)]
    facts = {("", "exit"): str(status), ("", "diagnostics"): diagnostics(log)}
    facts[("", "jobs")] = [name for name, _ in jobs]
    counts = {}
    for name, arguments in jobs:
        number = counts[name] = counts.get(name, 0) + 1
        if name == "cc1":
            result = compile_facts(arguments, paths)
        elif name == "cc1as":
            result = assemble_facts(arguments, paths)
        elif name == "link":
            result = link_facts(arguments, row_arguments, paths)
        else:
            continue
        facts.update({(f"{name}#{number}", fact): value for fact, value in result.items()})
    return facts


def assemble_facts(arguments, paths):
    facts = compile_facts(arguments, paths)
    facts["action"] = next((arguments[index + 1] for index, word in enumerate(arguments) if word == "-filetype"), "none")
    return facts


def text_of(value):
    if isinstance(value, list):
        value = ",".join(value)
    return re.sub(r"\s+", "_", value) if value else "none"


def differences(clang, tonic):
    found = []
    if "0" not in (clang[("", "exit")], tonic[("", "exit")]):
        clang, tonic = [{key: side[key] for key in (("", "exit"), ("", "diagnostics"))} for side in (clang, tonic)]
    for key in sorted(set(clang) | set(tonic)):
        job, fact = key
        if job and not all(any(other == job for other, _ in side) for side in (clang, tonic)):
            continue
        name = job.split("#")[0] + "." + fact if job else fact
        left, right = clang[key], tonic[key]
        if left == right:
            continue
        if isinstance(left, list) and set(left) != set(right):
            shared = set(left) & set(right)
            left_order, right_order = [[item for item in side if item in shared] for side in (left, right)]
            if left_order != right_order:
                found.append((name, text_of(left_order), text_of(right_order)))
            left, right = set(left), set(right)
        if isinstance(left, set):
            found += [(name, text_of(item), "none") for item in sorted(left - right)]
            found += [(name, "none", text_of(item)) for item in sorted(right - left)]
        else:
            found.append((name, text_of(left), text_of(right)))
    return list(dict.fromkeys(found))


class Row:
    def __init__(self, line, number):
        fields = line.split(None, 3)
        if len(fields) != 4:
            raise SystemExit(f"commands.txt:{number}: expected a name, language, target and arguments")
        self.name, self.language, self.target, rest = fields
        rest, arrow, message = rest.partition(" => ")
        words = shlex.split(rest)
        self.refusal = message.strip() if arrow else None
        self.environment = {}
        while words and re.match(r"[A-Z_]+=", words[0]):
            name, _, value = words.pop(0).partition("=")
            self.environment[name] = value
        self.arguments = words


class Accepted:
    def __init__(self, line, number):
        fields, colon, self.reason = line.partition(" : ")
        self.fields = fields.split()
        self.line = f"accepted.txt:{number}: {fields.strip()}"
        self.rows = self.fields[0].split(",")
        self.used = set()
        if len(self.fields) != 5 or not self.reason.strip():
            raise SystemExit(f"{self.line}: expected a row, target, fact, clang's value, tonic's value and a reason")

    def matches(self, values):
        if not all(fnmatch.fnmatchcase(value, pattern) for value, pattern in zip(values[1:], self.fields[1:])):
            return []
        return [row for row in self.rows if fnmatch.fnmatchcase(values[0], row)]

    def unused(self, rows):
        for pattern in self.rows:
            named = [row for row in rows if fnmatch.fnmatchcase(row.name, pattern)]
            reached = any(fnmatch.fnmatchcase(host_target(row.target), self.fields[1]) for row in named)
            if pattern not in self.used and (reached or all(row.target != "-" for row in named)):
                yield pattern


def host_target(target):
    if target != "-":
        return target
    arch = {"arm64": "aarch64", "amd64": "x86_64"}.get(platform.machine().lower(), platform.machine())
    return arch + {"darwin": "-macos", "win32": "-windows-gnu"}.get(sys.platform, "-linux-gnu")


def explain(accepted, row, target, difference):
    entries = []
    for entry in accepted:
        matched = entry.matches((row, host_target(target), *difference))
        entry.used.update(matched)
        entries += [entry] if matched else []
    return entries


def read_table(path, kind):
    lines = enumerate(path.read_text().splitlines(), 1)
    return [kind(line, number) for number, line in lines if line.strip() and not line.startswith("#")]


def clang_triple(target):
    return TRIPLES.get(target, target)


def clang_target(target):
    if target == "-" and sys.platform != "win32":
        return []
    return ["-target", clang_triple(host_target(target))]


def clang_arguments(row, target, sysroot, tools):
    darwin = re.search(r"-(apple|macos)", target) or target == "-" and sys.platform == "darwin"
    arguments = ["--driver-mode=" + ("g++" if row.language == "c++" else "gcc"), "--no-default-config",
                 "--start-no-unused-arguments", "--gcc-toolchain=" + str(sysroot)]
    if not any(argument.startswith(("-isysroot", "--sysroot")) for argument in row.arguments):
        arguments += ["-isysroot", str(sysroot)] if darwin else ["--sysroot=" + str(sysroot)]
    if darwin:
        arguments.append("-mlinker-version=" + LINKER_VERSION)
    if "wasm" not in target:
        linker = "ld64.lld" if darwin else "ld.lld"
        arguments += ["-fuse-ld=lld", "--ld-path=" + str(tools / (linker + EXE))]
    arguments.append("--end-no-unused-arguments")
    return arguments + clang_target(target)


def prepare(rows, clang, tonic, work, environment):
    tools = work / "tools"
    tools.mkdir()
    (work / "sysroot").mkdir()
    for linker in ("ld.lld", "ld64.lld"):
        (tools / (linker + EXE)).write_text("#!/bin/sh\nexit 1\n")
        (tools / (linker + EXE)).chmod(0o755)
    for target in sorted({row.target for row in rows if row.refusal is None}):
        directory = work / "inputs" / target
        for name, text in SOURCES.items():
            (directory / name).parent.mkdir(parents=True, exist_ok=True)
            (directory / name).write_text(text)
        (directory / "lib").mkdir()
        selected = clang_target(target)
        commands = [(clang, [*selected, "-c", "-fPIC", "a.c", "-o", "main.o"]),
                    (clang, [*selected, "-c", "-fPIC", "b.c", "-o", "b.o"]),
                    (tonic, ["ar", "rcs", "lib/libx.a", "b.o"])]
        if "linux" in target:
            commands += [(tonic, ["ld.lld", "-shared", "b.o", "-o", "lib/libshared.so"]),
                         (tonic, ["ld.lld", "-shared", "b.o", "-o", "lib/libboth.so"]),
                         (tonic, ["ar", "rcs", "lib/libboth.a", "b.o"])]
        for compiler, arguments in commands:
            status, log = compiler.run(arguments, directory, environment)
            if status:
                raise SystemExit(f"commands: cannot prepare the inputs for {target}\n{log}")


class Host:
    def __init__(self, clang, work, environment):
        (work / "a.c").write_text(SOURCES["a.c"])
        self.macos = set()
        for arch in ("arm64", "x86_64"):
            log = self.probe(clang, f"{arch}-apple-macos", work, environment)
            self.macos.add(re.search(r'"-triple" "\w+-apple-macosx?([\d.]+)"', log)[1])
            self.macos.add(re.search(r'"-platform_version" "macos" "([\d.]+)"', log)[1])
        links = [arguments for name, arguments in
                 printed_jobs(self.probe(clang, "x86_64-linux-gnu", work, environment)) if name == "link"]
        relro = ["-z", "relro"]
        self.linux_link = relro if without_first(links[0], relro) != links[0] else []
        name, version = platform.libc_ver()
        self.glibc = version.partition(".")[2] if name == "glibc" else None

    @staticmethod
    def probe(clang, triple, work, environment):
        row = argparse.Namespace(language="c", arguments=[])
        return clang.run([*clang_arguments(row, triple, work / "sysroot", work / "tools"), "a.c", "-###"], work, environment)[1]


def run_row(row, clang, tonic, work, base, host):
    environment = {**base, **row.environment}
    directory = Path(tempfile.mkdtemp(dir=work)).resolve()
    mode = "c++" if row.language == "c++" else "cc"
    selected = [mode] + ([] if row.target == "-" else ["-target", row.target])
    if row.refusal is not None:
        for name, text in SOURCES.items():
            (directory / name).parent.mkdir(parents=True, exist_ok=True)
            (directory / name).write_text(text)
        status, log = tonic.run([*selected, *row.arguments], directory, environment)
        if status == 0:
            return [("refusal", "refused", "accepted")], log
        if row.refusal not in log:
            return [("refusal", text_of(row.refusal), text_of((log.splitlines() or ["no message"])[0]))], log
        return [], log
    shutil.copytree(work / "inputs" / row.target, directory, dirs_exist_ok=True)
    roots = [work / "sysroot", clang.path.parent, clang.path.parent.parent / "lib", tonic.path.parent,
             environment["TONIC_GLOBAL_CACHE_DIR"], tempfile.gettempdir(), Path(tempfile.gettempdir()).resolve()]
    paths = Paths(directory, roots)
    arguments = clang_arguments(row, row.target, work / "sysroot", work / "tools") + row.arguments
    status, log = clang.run([*arguments, "-###"], directory, environment)
    linux = "linux" in host_target(row.target)
    host_link = host.linux_link if linux else []
    expected = observe(status, log, row.arguments, paths, host_link)
    if row.target != "-" and host.macos & {expected.get((job, "minimum-os")) for job in ("cc1#1", "link#1")}:
        arguments += ["-target", re.sub(r"(macosx?|darwin)$", "macos" + MACOS_DEFAULT, clang_triple(row.target))]
        status, log = clang.run([*arguments, "-###"], directory, environment)
        expected = observe(status, log, row.arguments, paths)
    status, trace = tonic.run([*selected, *row.arguments, "-###"], directory, environment)
    actual = observe(status, trace, row.arguments, paths)
    if row.target == "-" and host.glibc:
        actual = name_host_glibc(actual, host.glibc)
    if "link" in expected[("", "jobs")] and status == 0:
        actual = {key: value for key, value in actual.items() if not key[0].startswith("link")}
        _, trace = tonic.run([*selected, *row.arguments, "-v"], directory, environment)
        links = [job for job in printed_jobs(trace) if job[0] == "link"]
        expected[("", "link")] = "printed"
        actual[("", "link")] = "printed" if links else text_of("; ".join(sorted(diagnostics(trace))) or "not printed")
        if links:
            facts = link_facts(links[-1][1], row.arguments, paths)
            actual.update({("link#1", fact): value for fact, value in facts.items()})
        log += trace
    return differences(expected, actual), log


def check_reference(clang):
    commit = re.search(r"^llvm_commit=(\w+)$", (ROOT / "pins").read_text(), re.MULTILINE)[1]
    version = subprocess.run([str(clang.path), "--version"], stdout=subprocess.PIPE, text=True, check=True).stdout
    if commit not in version:
        raise SystemExit(f"commands: {clang.path} is not clang {commit}\n{version}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("tonic", type=Path)
    parser.add_argument("clang", type=Path)
    parser.add_argument("rows", nargs="*", help="only the rows whose name matches one of these patterns")
    parser.add_argument("--all", action="store_true", help="print the accepted differences too")
    args = parser.parse_args()
    rows = read_table(HERE / "commands.txt", Row)
    accepted = read_table(HERE / "accepted.txt", Accepted)
    names = [row.name for row in rows]
    if len(set(names)) != len(names):
        raise SystemExit("commands.txt: a row name is used twice")
    if args.rows:
        rows = [row for row in rows if any(fnmatch.fnmatchcase(row.name, pattern) for pattern in args.rows)]
    if not rows:
        raise SystemExit("commands: no rows match")
    jobs = int(os.environ.get("TONIC_JOBS") or os.cpu_count() or 4)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory).resolve()
        clang = Compiler(args.clang)
        tonic = Compiler(args.tonic)
        check_reference(clang)
        environment = {name: value for name, value in os.environ.items() if name not in HOST_VARIABLES}
        environment["TONIC_GLOBAL_CACHE_DIR"] = str(Path(environment.get("TONIC_GLOBAL_CACHE_DIR") or work / "cache").resolve())
        prepare(rows, clang, tonic, work, environment)
        host = Host(clang, work, environment)
        failed = 0
        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            for row, (found, _) in zip(rows, pool.map(lambda row: run_row(row, clang, tonic, work, environment, host), rows)):
                unexplained = 0
                for fact, left, right in found:
                    entries = explain(accepted, row.name, row.target, (fact, left, right))
                    if not entries:
                        unexplained += 1
                    if not entries or args.all:
                        state = "accepted" if entries else "differs"
                        print(f"{row.name} {row.target} {fact} {state}: clang {left}, tonic {right}")
                failed += unexplained != 0
                if not unexplained:
                    print(f"{row.name} {row.target} passed", flush=True)
    stale = [(entry, pattern) for entry in accepted for pattern in entry.unused(rows)] if not args.rows else []
    for entry, pattern in stale:
        print(f"{entry.line}: {pattern} has no such difference")
    print(f"commands: {len(rows)} rows, {failed} failed, {len(stale)} accepted entries unused")
    return 1 if failed or stale else 0


if __name__ == "__main__":
    sys.exit(main())
