import hashlib
import json
import os
import re
import shlex
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TARGET = "x86_64-linux-musl"


def source_files(source):
    def project(name):
        directory, = (source / name).glob("*/")
        return directory

    def files(base, patterns, includes, flags):
        options = ["-I" + str(base / d) for d in includes.split()] + flags
        for pattern in patterns.split():
            paths = sorted(base.glob(pattern))
            if not paths:
                raise FileNotFoundError(base / pattern)
            for path in paths:
                yield path, options

    sqlite = project("sqlite-source")
    amalgam = project("sqlite-amalgamation")
    make = (sqlite / "main.mk").read_text().replace("\\\n", " ")
    fuzz = re.search(r"^FUZZCHECK_OPT \+= +(-D.*)$", make, re.M)[1]
    sources = re.search(r"^FUZZCHECK_SRC = (.*)$", make, re.M)[1].split()
    if len(sources) < 2 or sources[0] != "sqlite3.c":
        raise ValueError("unexpected FUZZCHECK_SRC in SQLite main.mk")
    flags = ["-I" + str(amalgam), "-I" + str(sqlite / "test"), "-I" + str(sqlite / "ext/recover")]
    flags += shlex.split(fuzz)
    real = [(amalgam / "sqlite3.c", flags)]
    real += [(sqlite / s.removeprefix("$(TOP)/"), flags) for s in sources[1:]]
    real.append((sqlite / "test/speedtest1.c", ["-I" + str(amalgam), "-DSQLITE_OS_KV_OPTIONAL"]))
    real += list(files(
        project("zstd"),
        "lib/common/*.c lib/compress/*.c lib/decompress/*.c lib/decompress/*.S lib/dictBuilder/*.c "
        "programs/datagen.c programs/timefn.c programs/util.c tests/seqgen.c tests/fuzzer.c tests/zstreamtest.c",
        "lib lib/common lib/compress lib/dictBuilder lib/deprecated programs",
        ["-DXXH_NAMESPACE=ZSTD_", "-DDEBUGLEVEL=2", "-DZSTD_LEGACY_SUPPORT=0", "-DZSTD_MULTITHREAD",
         "-DZSTD_WINDOW_OVERFLOW_CORRECT_FREQUENTLY=1", "-Wno-deprecated-declarations"]))
    real += list(files(project("box2d"), "src/*.c shared/*.c test/*.c", "include src shared", ["-std=c17"]))
    return {
        "sqlite": [(amalgam / "sqlite3.c", [])],
        "cxx": list(files(ROOT / "tools", "*.cpp", "vendor/xz", ["-std=c++17"])),
        "real": real,
    }


def drivers(tonic, clang, cxx):
    # Only the target headers are shared. Do not infer any options from tonic.
    lib = tonic.parent / "lib"
    libc = lib / "libc/include"
    options = ["-target", TARGET]
    headers = []
    if cxx:
        options += ["-include", str(Path(__file__).with_name("libcxx-musl.h").resolve())]
        headers += [lib / "libcxx/include", lib / "libcxxabi/include"]
    headers += [libc / d for d in ("x86_64-linux-musl", "generic-musl", "x86-linux-any", "any-linux-any")]
    reference = [clang, "--driver-mode=" + ("g++" if cxx else "gcc"), *options,
                 "--sysroot=" + str(lib / TARGET), "-resource-dir", str(lib)]
    for directory in headers:
        reference += ["-isystem", str(directory)]
    return {"tonic": [tonic, "c++" if cxx else "cc", *options], "clang": reference}


def timed(command):
    start = time.perf_counter_ns()
    subprocess.run(command, stdout=subprocess.DEVNULL, check=True)
    return (time.perf_counter_ns() - start) / 1e9


def compare(tonic, clang, windows):
    # Windows tonic keeps forward slashes, as LLVM's MinGW build does, so an object may differ from upstream clang's
    # only where one holds '/' and the other '\\'. Every other difference, or any on another host, is a mismatch.
    if tonic == clang:
        return "equal"
    if not windows or len(tonic) != len(clang):
        return "mismatch"
    separators = {ord("/"), ord("\\")}
    if all(a == b or {a, b} == separators for a, b in zip(tonic, clang)):
        return "separator"
    return "mismatch"


TRIALS = {"sqlite": 10, "cxx": 10, "real": 5}


def compile_corpus(tonic, clang, source, results, override):
    windows = (results / "host").read_text().strip().endswith("-windows")
    if override is not None and override < 1:
        raise ValueError("TONIC_BAR_TRIALS must be positive")
    report = {}
    for name, files in source_files(source).items():
        repeats = override or TRIALS[name]
        compilers = drivers(tonic, clang, name == "cxx")
        times = {"tonic": [], "clang": []}
        hashes = {}
        obj = results / "bar.o"
        for trial in range(repeats):
            seconds = dict.fromkeys(compilers, 0.0)
            for index, (file, flags) in enumerate(files):
                order = list(compilers)
                if (trial + index) % 2:
                    order.reverse()
                pair, data = {}, {}
                for compiler in order:
                    obj.unlink(missing_ok=True)
                    command = compilers[compiler] + ["-O2", "-c", *flags, file, "-o", obj]
                    seconds[compiler] += timed(command)
                    data[compiler] = obj.read_bytes()
                    pair[compiler] = hashlib.sha256(data[compiler]).hexdigest()
                previous = hashes.setdefault(str(file), dict(pair))
                result = compare(data["tonic"], data["clang"], windows)
                if result == "separator":
                    previous["separator"] = True
                if (previous["tonic"], previous["clang"]) != (pair["tonic"], pair["clang"]) or result == "mismatch":
                    print(f"object mismatch {file} {pair}", file=sys.stderr)
                    previous["mismatch"] = True
            for compiler in compilers:
                times[compiler].append(seconds[compiler])
            print(name, trial + 1, seconds, file=sys.stderr, flush=True)
        obj.unlink()
        report[name] = {"times": times, "hashes": hashes, "flags": compilers}
    return report


def measure_startup(tonic, clang, rounds=31, arguments=("--version",)):
    pair = [("tonic", tonic), ("clang", clang)]
    samples = {name: [] for name, _ in pair}
    for _, exe in pair:
        timed([exe, *arguments])
    for _ in range(rounds):
        for name, exe in pair:
            samples[name].append(timed([exe, *arguments]) * 1000)
        pair.reverse()
    return samples


def main():
    tonic, clang, source, results = [Path(arg).absolute() for arg in sys.argv[1:]]
    report = {"startup_ms": measure_startup(tonic, clang)}
    trials = os.getenv("TONIC_BAR_TRIALS")
    report.update(compile_corpus(tonic, clang, source, results, int(trials) if trials else None))
    (results / "compiles.json").write_text(json.dumps(report, default=str, indent=2))
    if any(pair.get("mismatch") for name in ("sqlite", "cxx", "real")
           for pair in report[name]["hashes"].values()):
        sys.exit("R3 object comparison failed")


if __name__ == "__main__":
    main()
