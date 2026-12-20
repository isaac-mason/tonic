import hashlib
import json
import os
import re
import shlex
import subprocess
import sys
import time
from pathlib import Path
from statistics import median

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
    mode = "c++" if cxx else "cc"
    args = [tonic, mode, "-target", TARGET]
    # Replay the sysroot, defines and path mappings through the upstream driver.
    probe = ROOT / "tests/programs" / ("cxx.cpp" if cxx else "hello.c")
    trace = subprocess.check_output(args + ["-###", "-c", probe], stderr=subprocess.STDOUT, text=True)
    cc1 = shlex.split(next(line for line in trace.splitlines() if '"-cc1"' in line))
    triple = cc1[cc1.index("-triple") + 1]
    reference = [clang, "--driver-mode=" + ("g++" if cxx else "gcc"), "-target", triple,
                 "-nostdinc", "-fno-pic", "-fno-ident", "-no-canonical-prefixes", "-Qunused-arguments",
                 "--gcc-toolchain=" + str(tonic.parent / "lib"), "-Wno-builtin-macro-redefined"]
    for i, flag in enumerate(cc1):
        if flag in ("-isystem", "-D"):
            reference.extend([flag, cc1[i + 1]])
        elif flag.startswith("-fmacro-prefix-map="):
            reference.append(flag.replace("-fmacro-prefix-map=", "-ffile-prefix-map="))
    if "-isystem" not in reference or "-D" not in reference:
        raise ValueError(trace)
    return {"tonic": args, "clang": reference}


def timed(command):
    start = time.perf_counter_ns()
    subprocess.run(command, stdout=subprocess.DEVNULL, check=True)
    return (time.perf_counter_ns() - start) / 1e9


def compile_corpus(tonic, clang, source, results, repeats):
    if repeats < 1:
        raise ValueError("TONIC_BAR_TRIALS must be positive")
    report = {}
    for name, files in source_files(source).items():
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
                pair = {}
                for compiler in order:
                    obj.unlink(missing_ok=True)
                    command = compilers[compiler] + ["-O2", "-c", *flags, file, "-o", obj]
                    seconds[compiler] += timed(command)
                    pair[compiler] = hashlib.sha256(obj.read_bytes()).hexdigest()
                previous = hashes.setdefault(str(file), pair)
                if previous != pair or pair["tonic"] != pair["clang"]:
                    print(f"object mismatch {file} {pair}", file=sys.stderr)
                    previous["mismatch"] = True
            for compiler in compilers:
                times[compiler].append(seconds[compiler])
            print(name, trial + 1, seconds, file=sys.stderr, flush=True)
        obj.unlink()
        report[name] = {"times": times, "hashes": hashes, "flags": compilers}
    return report


def main():
    tonic, clang, source, results = [Path(arg).absolute() for arg in sys.argv[1:]]
    for exe in (tonic, clang):
        timed([exe, "--version"])
    report = {"version_ms": median(timed([tonic, "--version"]) for _ in range(31)) * 1000}
    report.update(compile_corpus(tonic, clang, source, results, int(os.getenv("TONIC_BAR_TRIALS", "3"))))
    (results / "compiles.json").write_text(json.dumps(report, default=str, indent=2))


if __name__ == "__main__":
    main()
