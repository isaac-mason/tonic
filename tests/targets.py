#!/usr/bin/env python3
import argparse
import collections
import concurrent.futures
import fnmatch
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROGRAMS = HERE / "targets"
sys.dont_write_bytecode = True
sys.path.insert(0, str(PROGRAMS))
import elf_file
import vm

COUNTS = {"linux-gnu": 61, "linux-musl": 68, "freebsd": 6, "netbsd": 23, "openbsd": 9}
FIELDS = ("name family pointer order machine flags osabi notes interpreter needed may_need ldbl glibc link run how libs triple options").split()
Row = collections.namedtuple("Row", FIELDS)
ALIASES = (
    ("arm-linux-gnueabihf", "arm-linux-gnu"), ("arm-linux-gnueabi", "arm-linux-gnusf"),
    ("arm-linux-musleabihf", "arm-linux-musl"), ("arm-linux-musleabi", "arm-linux-muslsf"),
    ("i386-linux-gnu", "x86-linux-gnu"), ("i486-linux-gnu", "x86-linux-gnu"), ("i586-linux-musl", "x86-linux-musl"),
    ("i686-linux-gnu", "x86-linux-gnu"), ("ppc64le-linux-gnu", "powerpc64le-linux-gnu"),
    ("mips64el-linux-gnuabi64", "mips64el-linux-gnu"), ("mips64el-linux-gnuabin32", "mips64el-linux-gnun32"),
    ("x86_64-unknown-freebsd14.0", "x86_64-freebsd"), ("amd64-unknown-openbsd7.9", "x86_64-openbsd"),
)
REFUSED = ("arc-linux-gnu", "csky-linux-gnu", "csky-linux-gnusf", "m68k-linux-gnu", "m68k-linux-musl", "m68k-netbsd",
           "x86-windows-gnu", "thumb-windows-gnu", "aarch64-maccatalyst", "x86_64-maccatalyst")
LIMITS = {
    "near-seek": "no seek past 4 GiB: qemu passes 32 bits of an n32 offset",
    "legacy-nan": "run without the flag of 2008 NaNs: qemu has no such 64-bit release 2 CPU",
}
# registered.hpp knows how a frame is laid out on x86_64, aarch64 and riscv.
REGISTERED_FRAMES = ("62", "183", "243")
OWN_LIBRARIES = {"libpart.so", "libpartxx.so", "libpartxxs.so", "libc++_shared.so", "libunwind.so.1"}
SHARED_CXX = (HERE / "shared-cxx" / "option.txt").read_text().strip()


class Failed(Exception):
    pass


class NotMeasured(Exception):
    pass


def load_rows(path):
    rows = []
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not line or line.startswith("#"):
            continue
        fields = line.split("|")
        if len(fields) != len(FIELDS):
            raise SystemExit(f"targets: {path}:{number} has {len(fields)} fields, not {len(FIELDS)}")
        rows.append(Row(*fields))
    names = [row.name for row in rows]
    if len(set(names)) != len(names):
        raise SystemExit("targets: a row is there twice")
    counted = dict(collections.Counter(row.family for row in rows))
    if counted != COUNTS:
        raise SystemExit(f"targets: the families count {counted}, not {COUNTS}")
    return rows


def run(command, directory, environment, timeout=1800):
    return subprocess.run([str(word) for word in command], cwd=directory, env=environment, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=timeout)


def must(command, directory, environment):
    result = run(command, directory, environment)
    if result.returncode:
        text = result.stderr.decode(errors="replace").strip().splitlines()
        raise Failed(f"{Path(str(command[0])).name} {' '.join(map(str, command[1:]))}: exit {result.returncode}: {text[0] if text else ''}")
    return result


def refused(command, action, directory, environment):
    result = run(command, directory, environment)
    lines = result.stderr.decode(errors="replace").strip().splitlines()
    if result.returncode == 0 or len(lines) != 1:
        raise Failed(f"{action} must be refused in one line: exit {result.returncode}, {len(lines)} lines")


def is_static_musl(row):
    return row.family == "linux-musl"


def shared_runtime(row):
    # With glibc the unwinder is the system's libgcc_s.
    return ["libc++_shared.so"] + ([] if row.family == "linux-gnu" else ["libunwind.so.1"])


def check_shared_cxx(row, name, path, file):
    wanted = {"program-cxx-shared": {"libpartxxs.so", *shared_runtime(row)}, "libpartxxs.so": set(shared_runtime(row)),
              "libc++_shared.so": set(shared_runtime(row)[1:])}.get(name, set())
    if wanted - set(file.needed):
        raise Failed(f"{name}: does not need {sorted(wanted - set(file.needed))}")
    if wanted and file.runpath != ["$ORIGIN"]:
        raise Failed(f"{name}: looks for its libraries in {file.runpath}, not beside itself")
    if name in ("program-cxx-shared", "libpartxxs.so"):
        found = re.findall(r"(?:libc\+\+|libc\+\+abi|libunwind)\.a\b", path.with_name(name + ".map").read_text(errors="replace"))
        if found:
            raise Failed(f"{name}: holds its own copy of {sorted(set(found))}")


def build(row, directory, settings):
    tonic, environment = settings.tonic, settings.environment
    for name in ("shared.h", "library.c", "program.c", "shared.hpp", "registered.hpp", "library.cpp", "program.cpp", "object.c", "object.cpp"):
        shutil.copyfile(PROGRAMS / name, directory / name)
    target = ["-target", row.name, "-O2"]
    expected = f"-DEXPECTED_LDBL_MANT_DIG={row.ldbl}"
    if row.link == "no-compile":
        refused([tonic, "cc", *target, "-c", "object.c"], "compiling", directory, environment)
        return {}, {}
    if row.link == "no-link":
        for source, compiler in (("library.c", "cc"), ("program.c", "cc"), ("library.cpp", "c++"), ("program.cpp", "c++")):
            must([tonic, compiler, *target, expected, "-c", source, "-o", source + ".o"], directory, environment)
        must([tonic, "ar", "rcs", "libobjects.a", "library.c.o", "library.cpp.o"], directory, environment)
        refused([tonic, "cc", *target, "program.c.o", "library.c.o", "-o", "program"], "linking", directory, environment)
        return {}, {}
    dynamic = ["-dynamic"] if row.family == "linux-musl" else []
    executables, libraries = {}, {}
    for compiler, language, library, suffix in (("cc", "c", "libpart.so", ""), ("c++", "c++", "libpartxx.so", "-cxx")):
        extension = "c" if language == "c" else "cpp"
        standard = [] if language == "c" else ["-std=c++17"]
        must([tonic, compiler, *target, *standard, "-fPIC", "-shared", f"library.{extension}", "-o", library], directory, environment)
        linked = ["-L.", "-l" + library[3:-3]] if language == "c" else [f"library.{extension}"]
        must([tonic, compiler, *target, *standard, *dynamic, expected, f"program.{extension}", *linked,
              "-o", f"program{suffix}", "-lpthread", "-lm"], directory, environment)
        libraries[library] = directory / library
        executables[f"program{suffix}"] = directory / f"program{suffix}"
        if is_static_musl(row):
            name = f"program{suffix}-static"
            must([tonic, compiler, *target, *standard, "-static", expected, f"program.{extension}", f"library.{extension}",
                  "-o", name, "-lpthread", "-lm"], directory, environment)
            executables[name] = directory / name
    shared = [tonic, "c++", *target, "-std=c++17", SHARED_CXX]
    must([*shared, "-fPIC", "-shared", "library.cpp", "-Wl,-soname,libpartxxs.so,-Map=libpartxxs.so.map", "-o", "libpartxxs.so"], directory, environment)
    must([*shared, expected, "program.cpp", "libpartxxs.so", "-Wl,-Map=program-cxx-shared.map", "-o", "program-cxx-shared", "-lpthread", "-lm"], directory, environment)
    for name in shared_runtime(row):
        runtime = must([tonic, "c++", *target, f"-print-file-name={name}"], directory, environment)
        shutil.copyfile(runtime.stdout.decode().strip(), directory / name)
    for name in ("libpartxxs.so", *shared_runtime(row)):
        libraries[name] = directory / name
    executables["program-cxx-shared"] = directory / "program-cxx-shared"
    return executables, libraries


def front_end_job(command, directory, settings):
    result = run([*command, "-###"], directory, settings.environment)
    job = next((line for line in result.stderr.decode(errors="replace").splitlines() if '"-cc1"' in line), "")
    return {word for word in shlex.split(job) if "/" not in word}


def check_objects(row, directory, settings):
    options = [] if row.options == "-" else row.options.split()
    common = ["-c", "-O2", "-ffreestanding", "-fPIC", "-fno-ident"]
    for source, compiler, extra, driver in (("object.c", "cc", [], []),
                                            ("object.cpp", "c++", ["-std=c++17", "-fexceptions", "-nostdinc++"], ["--driver-mode=g++"])):
        must([settings.tonic, compiler, "-target", row.name, *common, *extra, source, "-o", source + ".tonic.o"], directory, settings.environment)
        must([settings.clang, *driver, f"--target={row.triple}", *options, *common, *extra, source, "-o", source + ".clang.o"],
             directory, settings.environment)
        ours = (directory / (source + ".tonic.o")).read_bytes()
        if ours != (directory / (source + ".clang.o")).read_bytes():
            tonic_job = front_end_job([settings.tonic, compiler, "-target", row.name, *common, *extra, source], directory, settings)
            clang_job = front_end_job([settings.clang, *driver, f"--target={row.triple}", *options, *common, *extra, source], directory, settings)
            raise Failed(f"the object of {source} differs from the reference clang's; only tonic: {' '.join(sorted(tonic_job - clang_job))}; "
                         f"only clang: {' '.join(sorted(clang_job - tonic_job))}")


def check_header(row, name, file):
    if file.bits != int(row.pointer) or file.order != row.order:
        raise Failed(f"{name}: ELF class {file.bits} {file.order}, not {row.pointer} {row.order}")
    if file.machine != int(row.machine):
        raise Failed(f"{name}: machine {file.machine}, not {row.machine}")
    value, mask = (int(part, 16) for part in row.flags.split("/"))
    if file.flags & mask != value:
        raise Failed(f"{name}: e_flags {file.flags:#x} under {mask:#x} is not {value:#x}")
    if str(file.osabi) not in row.osabi.split(","):
        raise Failed(f"{name}: OS ABI {file.osabi}, not {row.osabi}")


def plain(name, row):
    if row.family == "openbsd" and ".so" in name:
        return name.split(".so")[0] + ".so"
    return name


def check_notes(row, name, file):
    if row.notes == "-":
        return
    found = file.notes()
    for wanted in row.notes.split(","):
        label, _, value = wanted.partition("=")
        owner, kind = label.split(":")
        matching = [note for note in found if note.name == owner and note.type == int(kind)]
        if not matching:
            raise Failed(f"{name}: no {owner} note of type {kind}")
        if value and value.isdigit():
            number = int.from_bytes(matching[0].desc[:4], file.order)
            if number != int(value):
                raise Failed(f"{name}: the {owner} note says {number}, not {value}")
        elif value and matching[0].desc.rstrip(b"\0").decode("latin-1") != value:
            raise Failed(f"{name}: the {owner} note says {matching[0].desc!r}, not {value}")


def check_stack_end(row, name, file):
    # The start files of FreeBSD's other CPUs have no unwind information, or are C that saves the caller's address, 0.
    if row.family != "freebsd" or file.machine not in (62, 183, 243):
        return
    found = file.unwind_of_entry()
    if not found or found[1][:2] != bytes([7, found[0]]):
        raise Failed(f"{name}: a stack walk does not end at the start of the program")


def check_elf(row, executables, libraries):
    allowed = {row.needed} | set(row.may_need.split(",")) - {"-"}
    for name, path in {**libraries, **executables}.items():
        file = elf_file.read(path)
        check_header(row, name, file)
        check_shared_cxx(row, name, path, file)
        needed = {plain(entry, row) for entry in file.needed if entry not in OWN_LIBRARIES}
        if name.endswith("-static"):
            if file.interpreter or file.needed:
                raise Failed(f"{name}: a static program needs {file.interpreter or file.needed}")
        else:
            if needed - allowed:
                raise Failed(f"{name}: needs {sorted(needed - allowed)}, which a program of the system does not")
            if name in executables:
                if file.interpreter != row.interpreter:
                    raise Failed(f"{name}: the dynamic linker is {file.interpreter}, not {row.interpreter}")
                if row.needed not in needed:
                    raise Failed(f"{name}: does not need {row.needed}")
        if name in executables:
            check_notes(row, name, file)
            check_stack_end(row, name, file)


def inside(root, path):
    for _ in range(40):
        if not path.is_symlink():
            return path
        link = os.readlink(path)
        path = root / link.lstrip("/") if os.path.isabs(link) else path.parent / link
    return path


def real_libraries(root):
    found = {}
    for directory, _, names in os.walk(root):
        for name in names:
            if ".so" in name:
                found.setdefault(name, []).append(inside(root, Path(directory) / name))
    return found


def find_library(index, name, row):
    names = [name]
    if row.family == "openbsd":
        names = sorted(entry for entry in index if entry.startswith(name + ".")) or names
    if row.family == "linux-musl" and name == "libc.so":
        names += [row.interpreter.rsplit("/", 1)[1]]
    for candidate in names:
        for path in index.get(candidate, []):
            try:
                return elf_file.read(path)
            except (ValueError, OSError):
                continue
    return None


def check_symbols(row, executables, libraries, root):
    index = real_libraries(root)
    built = {name: elf_file.read(path) for name, path in libraries.items()}
    for name, path in {**libraries, **executables}.items():
        if name.endswith("-static"):
            continue
        file = elf_file.read(path)
        wanted = list(file.needed)
        if file.interpreter:
            wanted.append(file.interpreter.rsplit("/", 1)[1])
        defined = collections.defaultdict(set)
        for entry in wanted:
            library = built.get(entry) or find_library(index, entry, row)
            if library is None:
                if file.interpreter and entry == file.interpreter.rsplit("/", 1)[1]:
                    continue
                raise Failed(f"{name}: the system's libraries have no {entry}")
            for symbol in library.symbols():
                if symbol.defined:
                    defined[symbol.name].add((symbol.version, symbol.hidden))
        for symbol in file.symbols():
            if symbol.defined or symbol.weak:
                continue
            versions = defined.get(symbol.name, set())
            if symbol.version is None:
                held = any(not hidden or version is None for version, hidden in versions)
            else:
                held = any(version == symbol.version for version, _ in versions)
            if not held:
                at = f"@{symbol.version}" if symbol.version else ""
                raise Failed(f"{name}: {symbol.name}{at} is not in the system's libraries")


def expected_output(row, name):
    if "-cxx" in name:
        text = (PROGRAMS / "program-cxx.txt").read_bytes()
        return text if row.machine in REGISTERED_FRAMES else text.replace(b"registered=caught", b"registered=skipped")
    # OpenBSD runs no destructor function of a program that has threads, not even one its own compiler built.
    return (PROGRAMS / ("program-openbsd.txt" if row.family == "openbsd" else "program.txt")).read_bytes()


def judge(row, name, status, output, errors=b""):
    if status != 0 or output.replace(b"\r", b"") != expected_output(row, name):
        shown = output.decode(errors="replace").strip().replace("\n", " / ")[:300]
        said = errors.decode(errors="replace").strip().replace("\n", " / ")[:300]
        raise Failed(f"{name}: exit {status}, output: {shown}" + (f", errors: {said}" if said else ""))


def run_names(row, executables):
    if row.family != "linux-musl":
        return list(executables)
    static = [name for name in executables if name.endswith("-static")]
    if row.libs.startswith("alpine-"):
        return list(executables)
    return static


def run_qemu(row, directory, executables, settings):
    machine, *limits = row.how.split("/")
    emulator, _, cpu = machine.partition(":")
    if shutil.which(emulator) is None:
        raise NotMeasured(f"no {emulator}")
    for name in run_names(row, executables):
        command = [emulator]
        if cpu:
            command += ["-cpu", cpu]
        if "near-seek" in limits:
            command += ["-E", "TARGETS_NEAR_SEEK=1"]
        program = directory / name
        if "legacy-nan" in limits:
            program = directory / f"{name}-legacy-nan"
            data = bytearray((directory / name).read_bytes())
            flags = slice(36, 40) if data[4] == 1 else slice(48, 52)
            data[flags] = (int.from_bytes(data[flags], row.order) & ~0x400).to_bytes(4, row.order)
            program.write_bytes(data)
            program.chmod(0o755)
        if not name.endswith("-static"):
            root = settings.sysroot(row)
            command += ["-L", root]
            if not name.endswith("-shared"):
                command += ["-E", f"LD_LIBRARY_PATH={directory}"]
        result = run([*command, program], directory, settings.environment, timeout=600)
        judge(row, name, result.returncode, result.stdout, result.stderr)
    return [LIMITS[limit] for limit in limits]


class Settings:
    def __init__(self, arguments):
        self.tonic = Path(arguments.tonic).resolve()
        self.clang = Path(arguments.clang).resolve() if arguments.clang else None
        self.work = Path(arguments.work).resolve()
        self.sysroots = Path(arguments.sysroots).resolve() if arguments.sysroots else None
        self.skip = set(arguments.skip.split(",")) - {""}
        self.bytes_only = arguments.bytes_only
        self.runs = dict(entry.partition("=")[::2] for entry in arguments.run)
        self.environment = dict(os.environ, TONIC_GLOBAL_CACHE_DIR=str(self.work / "cache"))

    def sysroot(self, row):
        root = self.sysroots / row.libs if self.sysroots else None
        if row.libs == "-" or root is None or not root.is_dir():
            raise NotMeasured(f"no folder of real libraries {row.libs}")
        return root


def group_of(row):
    return "qemu" if row.run == "qemu" else row.how if row.run == "vm" else None


def measure(row, settings):
    directory = settings.work / "rows" / row.name
    shutil.rmtree(directory, ignore_errors=True)
    directory.mkdir(parents=True)
    executables, libraries = build(row, directory, settings)
    digests = []
    for name, path in sorted({**executables, **libraries}.items()):
        digests.append(f"{row.name} {name} {hashlib.sha256(path.read_bytes()).hexdigest()}")
    if settings.bytes_only:
        return directory, executables, digests, "bytes recorded"
    skipped = []
    if row.link == "no-compile":
        skipped.append("no object to compare")
    elif "compare" in settings.skip:
        skipped.append("objects not compared")
    else:
        if settings.clang is None:
            raise NotMeasured("no reference clang")
        check_objects(row, directory, settings)
    if row.link == "link":
        check_elf(row, executables, libraries)
        if "symbols" in settings.skip:
            skipped.append("symbols not compared")
        elif row.libs == "-":
            skipped.append("no real libraries to compare symbols with")
        else:
            check_symbols(row, executables, libraries, settings.sysroot(row))
    return directory, executables, digests, ", ".join(skipped)


def not_run(row, note):
    if row.run == "checked":
        reason = row.how
    else:
        reason = f"runs in the {group_of(row)} job"
    return "checked, not run: " + "; ".join(filter(None, (reason, note)))


def one_row(row, settings):
    try:
        directory, executables, digests, note = measure(row, settings)
        if "program-cxx" in executables and row.machine not in REGISTERED_FRAMES:
            note = ", ".join([*filter(None, [note]), "no registered frame"])
        if settings.bytes_only:
            return "bytes recorded", digests, None
        group = group_of(row)
        if group not in settings.runs:
            return not_run(row, note), digests, None
        if group == "qemu":
            note = ", ".join([*filter(None, [note]), *run_qemu(row, directory, executables, settings)])
            return "passed" + (f" ({note})" if note else ""), digests, None
        return None, digests, (row, directory, executables, note)
    except NotMeasured as error:
        return f"not measured: {error}", [], None
    except (Failed, OSError, ValueError, subprocess.TimeoutExpired) as error:
        return f"failed: {error}", [], None


def one_alias(alias, name, settings):
    directory = settings.work / "names" / alias
    shutil.rmtree(directory, ignore_errors=True)
    directory.mkdir(parents=True)
    shutil.copyfile(PROGRAMS / "object.c", directory / "object.c")
    try:
        for target, output in ((name, "name.o"), (alias, "alias.o")):
            must([settings.tonic, "cc", "-target", target, "-c", "-O2", "-ffreestanding", "object.c", "-o", output],
                 directory, settings.environment)
        if (directory / "name.o").read_bytes() != (directory / "alias.o").read_bytes():
            return f"failed: {alias} does not give the object of {name}"
        return "passed"
    except (Failed, OSError, subprocess.TimeoutExpired) as error:
        return f"failed: {error}"


def one_refusal(name, settings):
    directory = settings.work / "names" / name
    shutil.rmtree(directory, ignore_errors=True)
    directory.mkdir(parents=True)
    shutil.copyfile(PROGRAMS / "object.c", directory / "object.c")
    result = run([settings.tonic, "cc", "-target", name, "-c", "object.c"], directory, settings.environment)
    lines = result.stderr.decode(errors="replace").strip().splitlines()
    if result.returncode == 0 or len(lines) != 1:
        return f"failed: not refused in one line: exit {result.returncode}, {len(lines)} lines"
    return "passed"


def vm_verdicts(group, pending, settings):
    bundle = settings.work / "bundle" / group
    shutil.rmtree(bundle, ignore_errors=True)
    wanted = []
    for row, directory, executables, _ in pending:
        target = bundle / row.name
        target.mkdir(parents=True)
        for path in [*executables.values(), *directory.glob("*.so"), *directory.glob("*.so.1")]:
            shutil.copy2(path, target / path.name)
        wanted += [(row.name, name) for name in executables]
    try:
        results = vm.run(group, Path(settings.runs[group]).resolve(), bundle, wanted, settings.work / "vm" / group)
    except (vm.Error, OSError, subprocess.SubprocessError) as error:
        return {row.name: f"not measured: {group}: {error}" for row, *_ in pending}
    verdicts = {}
    for row, _, executables, note in pending:
        try:
            for name in executables:
                if (row.name, name) not in results:
                    raise NotMeasured(f"{name} gave no result in {group}")
                judge(row, name, *results[row.name, name])
            verdicts[row.name] = "passed" + (f" ({note})" if note else "")
        except NotMeasured as error:
            verdicts[row.name] = f"not measured: {error}"
        except Failed as error:
            verdicts[row.name] = f"failed: {error}"
    return verdicts


def main():
    parser = argparse.ArgumentParser(description="Build and check the targets of tests/targets.txt.")
    parser.add_argument("tonic", nargs="?")
    parser.add_argument("--work", default="targets-work")
    parser.add_argument("--clang", help="the reference clang that objects are compared with")
    parser.add_argument("--sysroots", help="a folder holding each system's libraries under the name the row gives")
    parser.add_argument("--filter", action="append", default=[], help="a row name or pattern, may be given again")
    parser.add_argument("--shard", default="1/1")
    parser.add_argument("--group", help="only the rows that run in this group: qemu or a vm group")
    parser.add_argument("--jobs", type=int, default=os.cpu_count())
    parser.add_argument("--run", action="append", default=[], help="qemu, or <vm group>=<image>")
    parser.add_argument("--skip", default="", help="compare, symbols")
    parser.add_argument("--bytes-only", action="store_true")
    parser.add_argument("--digests")
    parser.add_argument("--list", action="store_true")
    arguments = parser.parse_args()

    rows = load_rows(HERE / "targets.txt")
    items = [(row.name, "row", row) for row in rows]
    items += [(f"alias:{alias}", "alias", (alias, name)) for alias, name in ALIASES]
    items += [(f"refused:{name}", "refused", name) for name in REFUSED]
    if arguments.filter:
        for pattern in arguments.filter:
            if not any(fnmatch.fnmatchcase(label, pattern) for label, *_ in items):
                raise SystemExit(f"targets: no row matches {pattern}")
        items = [item for item in items if any(fnmatch.fnmatchcase(item[0], pattern) for pattern in arguments.filter)]
    if arguments.group:
        items = [item for item in items if item[1] == "row" and group_of(item[2]) == arguments.group]
    index, _, count = arguments.shard.partition("/")
    if not (index.isdigit() and count.isdigit() and 1 <= int(index) <= int(count)):
        raise SystemExit(f"targets: --shard wants i/n, not {arguments.shard}")
    items = items[int(index) - 1::int(count)]
    if not items:
        raise SystemExit("targets: no rows in this shard")
    if arguments.list:
        print("\n".join(label for label, *_ in items))
        return
    if not arguments.tonic:
        parser.error("the path of tonic is needed")
    unknown = set(arguments.skip.split(",")) - {"", "compare", "symbols"}
    if unknown:
        parser.error(f"--skip does not know {sorted(unknown)}")
    settings = Settings(arguments)
    groups = {group_of(row) for row in rows} - {None}
    for group in settings.runs:
        if group not in groups:
            parser.error(f"--run does not know {group}")

    bad = 0
    digests = []
    pending = collections.defaultdict(list)

    def report(label, verdict):
        nonlocal bad
        print(f"{label}: {verdict}", flush=True)
        if verdict.startswith(("failed", "not measured")):
            bad += 1

    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, arguments.jobs)) as pool:
        futures = {}
        for label, kind, item in items:
            if kind == "row":
                futures[pool.submit(one_row, item, settings)] = (label, kind)
            elif settings.bytes_only:
                continue
            elif kind == "alias":
                futures[pool.submit(one_alias, *item, settings)] = (label, kind)
            else:
                futures[pool.submit(one_refusal, item, settings)] = (label, kind)
        for future in concurrent.futures.as_completed(futures):
            label, kind = futures[future]
            if kind != "row":
                report(label, future.result())
                continue
            verdict, found, waiting = future.result()
            digests += found
            if waiting:
                pending[group_of(waiting[0])].append(waiting)
            else:
                report(label, verdict)
    for group, waiting in sorted(pending.items()):
        for name, verdict in sorted(vm_verdicts(group, waiting, settings).items()):
            report(name, verdict)
    if arguments.digests:
        Path(arguments.digests).write_text("".join(line + "\n" for line in sorted(digests)), encoding="utf-8", newline="\n")
    print(f"targets: {len(items)} rows, {bad} failed or not measured")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
