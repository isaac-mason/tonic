import argparse
import json
import math
import re
import sys
from datetime import datetime, timezone
from pathlib import Path
from statistics import median

from matrix import targets, versions
from update import (COMPONENTS, expected_evidence, validate_evidence,
                    validate_logs)

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / ".github/scripts"))
import attempts

UPSTREAM_TOOL_HOSTS = {"x86_64-linux", "aarch64-linux", "aarch64-windows"}
HOSTS = ["aarch64-macos", "x86_64-macos", "aarch64-linux", "x86_64-linux", "aarch64-windows", "x86_64-windows"]
BUILDERS = {"aarch64-macos": "aarch64-macos", "x86_64-macos": "aarch64-macos",
            "aarch64-linux": "aarch64-linux", "x86_64-linux": "x86_64-linux",
            "aarch64-windows": "aarch64-windows", "x86_64-windows": "x86_64-windows"}
ALLOWED_BUILDERS = {(builder, host) for host, builder in BUILDERS.items()}
TARGETS = [h + {"macos": "", "linux": "-musl", "windows": "-gnu"}[h.split("-")[1]] for h in HOSTS]
UBSAN = TARGETS + ["x86_64-linux-gnu", "aarch64-linux-gnu", "x86_64-linux-gnu.2.28", "aarch64-linux-gnu.2.38"]
PROGRAMS = ["hello", "threads", "cxx", "debug"]
SHA = re.compile("[0-9a-f]{64}")
PINS = dict(line.split("=", 1) for line in (Path(__file__).resolve().parents[2] / "pins").read_text().splitlines()
            if line.startswith("llvm_"))
VERSION = PINS["llvm_tag"].removeprefix("llvmorg-")
BINARIES = {
    "aarch64-windows": f"clang+llvm-{VERSION}-aarch64-pc-windows-msvc.tar.xz",
    "aarch64-linux": f"LLVM-{VERSION}-Linux-ARM64.tar.zst",
    "x86_64-linux": f"LLVM-{VERSION}-Linux-X64.tar.zst",
}
TOOLS = set("cc c++ ld.lld ld64.lld lld-link wasm-ld ar ranlib objcopy rc dlltool lib clang-scan-deps".split())
WASM = {"wasm32-freestanding", "wasm64-freestanding"}
MAC11 = ["x86_64-macos.11.0", "aarch64-macos.11.0"]
CORPORA = {"sqlite": 1, "cxx": 9, "real": 125}
LIBRARIES = ["x86_64-linux-musl", "aarch64-linux-musl", "x86_64-linux-gnu", "aarch64-linux-gnu"]


def sanitizer_rows(names, *linux, macos=()):
    return {(t, p) for t in names for p in ("c", "cxx", *(linux if "-linux-" in t else macos if "macos" in t else ()))}


EXPECTED = {
    "programs": ({(t, p) for t in UBSAN + MAC11 for p in PROGRAMS}
                 | {(t, "library") for t in LIBRARIES} | {(t, "shared") for t in TARGETS if "-linux-" not in t} | {(t, "wasm") for t in WASM}),
    "ubsan": sanitizer_rows(UBSAN + MAC11, "pie"),
    "asan": sanitizer_rows([t for t in UBSAN if t != "aarch64-windows-gnu"], "pie", "mismatch", macos=("mismatch",)),
    "tsan": sanitizer_rows([t for t in UBSAN if "windows" not in t], "pie", "new", macos=("new",)),
}
SANITIZERS = {suite: {key for key in EXPECTED[suite] if key[0] not in MAC11} for suite in ("asan", "tsan", "ubsan")}
REJECTIONS = {
    "asan": {("aarch64-windows-gnu", p) for p in ("c", "cxx")},
    "tsan-negative": {(t, p) for t in TARGETS if "windows" in t for p in ("cc", "c++")},
}
TRIPLES = dict(targets())
CURRENT = {*TARGETS, "x86_64-linux-gnu", "aarch64-linux-gnu", *WASM}


def glibc_targets(names):
    return {name + "." + ".".join(map(str, version)) for name in names if TRIPLES[name]
            for version in versions() if version >= TRIPLES[name]}


GLIBC, CURRENT_GLIBC = glibc_targets(TRIPLES), glibc_targets(CURRENT)


def cases(target):
    if target in WASM:
        return {"wasm"}
    if target.endswith("-freestanding"):
        return {".c", ".cpp"}
    if target == "wasm32-wasi-musl":
        return {"hello", "debug"}
    return set(PROGRAMS)


def runs_of(names):
    return {(t, "hello-debug" if p == "debug" else p) for t in names
            for p in ({"hello", "threads"} if t in WASM else cases(t)) if not p.startswith(".")}


RUNS, CURRENT_RUNS = runs_of(TRIPLES), runs_of(CURRENT)

REQUIRED = [
    "wrong host",
    "invalid measurement",
    "missing scoreboard results",
    "R1 release targets",
    "R1 current targets",
    "R1 current execution",
    "R1 current execution coverage",
    "R1 current execution on this host",
    "R1 current runtime coverage",
    "R2 target identity",
    *(f"R2 {suite} {line}" for suite in EXPECTED for line in ("rows", "digests", "identity")),
    *(f"R3 {corpus} {line}" for corpus in CORPORA for line in ("objects", "separator rule off Windows")),
    "R3/R4 baseline",
    *(f"R6 {suite} {line}" for suite in SANITIZERS for line in ("support", "on this host")),
    "R6 tsan-negative rows",
    "R6 ASan rejection",
    "R6 TSan rejection",
    "R6 runtime coverage",
    "R7 update checks",
]
UNDECIDED = [
    "R1 current glibc",
    "R1 tools",
    "R1 prebuilt",
    "R1 cache",
    "R1 tool outputs",
    "R1 tool output identity",
    "R1 tool output upstream",
    "R2 glibc identity",
    "R2 other target identity",
    "R2/R7 invalid build run",
    "R2/R7 missing stage 2 and CI measurements",
    "R4/R5 stage 2 release required",
    "R4/R5 package source",
    "R4/R5 package attempt",
    "R4/R5 package host",
    "R4/R5 compiler digest",
    "R4/R5 archive digest",
    "R7 build run attempt",
    "R7 build run identity",
    "R7 build manifest",
    "R7 malformed build job",
    "R7 missing build",
    "R7 duplicate stage 2 build",
    "R7 incomplete build",
    "R7 invalid stage 2 result",
    "R7 missing stage 2 result",
    "R7 cross step",
    "R7 CI conclusion",
    "R7 live conclusion",
    "R7 live failed dependency",
]
NOT_REQUIRED = [
    "R1 other targets",
    "R1 other glibc",
    "R1 other execution",
    "R1 other runtime coverage",
    "R2 other target coverage",
    "R2 other glibc coverage",
    *(f"R4 {corpus} {line}" for corpus in CORPORA for line in ("samples", "time")),
    "R4 tonic startup samples",
    "R4 clang startup samples",
    "R4 startup slower than upstream Clang",
    "R4/R5 practice build",
    "R5 sizes",
    "R5 archive",
    "R5 installed",
    "R5 largest files",
    "R7 invalid stage 2 timing",
    "R7 missing compile job count",
    "R7 stage 2 time on 12 jobs",
    "R7 CI time",
    "R7 live CI time",
]
BLOCKS = {**dict.fromkeys(REQUIRED + UNDECIDED, True), **dict.fromkeys(NOT_REQUIRED, False)}
assert len(BLOCKS) == len(REQUIRED) + len(UNDECIDED) + len(NOT_REQUIRED)


class Gate:
    def __init__(self):
        self.failed, self.unmet = set(), set()

    def check(self, ok, measure, detail="", host=""):
        messages = self.failed if BLOCKS[measure] else self.unmet
        if not ok:
            messages.add(" ".join(filter(None, (host, measure, detail))))


def shortfall(got, wanted):
    return f"({len(wanted - got)} of {len(wanted)} did not pass or were not measured)"


def on_host(target, host):
    arch, system = host.split("-")
    return target.startswith(arch + "-") and f"-{system}" in target


def positive(values):
    return (isinstance(values, list) and bool(values)
            and all(type(x) in (int, float) and math.isfinite(x) and x > 0 for x in values))


def read_sizes(directory):
    try:
        sizes = json.loads((directory / "sizes.json").read_text())
    except (OSError, ValueError):
        return {}
    return sizes if isinstance(sizes, dict) else {}


def valid_hashes(name, hashes):
    if isinstance(hashes, str):
        hashes = [hashes]
    return len(hashes) == {"library": 3, "shared": 2, "wasm": 2}.get(name, 1) and all(map(SHA.fullmatch, hashes))


def suite_results(directory, suite, check):
    hashes, passed, rejected = {}, set(), set()
    seen = set()
    rows = f"R6 {suite} rows" if suite == "tsan-negative" else f"R2 {suite} rows"
    for line in (directory / (suite + ".txt")).read_text().splitlines():
        cols = line.split()
        if len(cols) < 3:
            check(False, rows, "(invalid row)")
            continue
        key = tuple(cols[:2])
        check(key not in seen, rows, "(duplicate row)")
        seen.add(key)
        if suite == "programs":
            if valid_hashes(key[1], cols[2:]):
                hashes[key] = cols[2:]
        elif cols[2:] == (["rejected", "-"] if suite == "asan" else ["rejected"]):
            rejected.add(key)
        elif cols[2] in ("passed", "built") and valid_hashes(key[1], cols[3:]):
            hashes[key] = cols[3:]
            if cols[2] == "passed":
                passed.add(key)
    if suite in REJECTIONS:
        label = "ASan" if suite == "asan" else "TSan"
        check(rejected == REJECTIONS[suite], f"R6 {label} rejection")
    if suite in EXPECTED:
        names = ["(" + ", ".join(f"{label} {' '.join(key)}" for key in sorted(keys)) + ")"
                 for label, keys in (("missing", EXPECTED[suite] - hashes.keys()),
                                     ("unlisted", hashes.keys() - EXPECTED[suite])) if keys]
        check(not names, f"R2 {suite} digests", " ".join(names))
        if suite != "programs":
            check(not names, f"R6 {suite} support", " ".join(names))
    check(seen == hashes.keys() | rejected, rows, "(invalid status or digest)")
    return hashes, passed, rejected


def baseline(host, text, check):
    if host == "x86_64-windows":
        recipe = "build_llvm_release.bat, Sema.cpp IR PGO, no ThinLTO"
    elif host.endswith("macos"):
        recipe = "clang/cmake/caches/Release.cmake, ThinLTO + PGO"
    else:
        check(re.fullmatch("LLVM " + re.escape(BINARIES[host]) + r" \(sha256:[0-9a-f]{64}\)", text), "R3/R4 baseline")
        return "LLVM binary" if text.startswith("LLVM ") else text
    check(re.fullmatch(f"Source {PINS['llvm_commit']}, " + re.escape(recipe) + r", build [0-9]+", text), "R3/R4 baseline")
    return "Source, " + recipe.split("/")[-1] if recipe in text else text


def history_of(run):
    history = run.get("attempts")
    return history if isinstance(history, list) and history and len(history) == run.get("attempt") else None


def tested_attempt(directory, name="update.json"):
    try:
        attempt = json.loads((directory / name).read_text()).get("attempt")
    except (OSError, ValueError, AttributeError):
        return None
    return int(attempt) if isinstance(attempt, str) and attempt.isdigit() else None


def package_source(host, directory, digest, run, check, tested):
    metadata = directory / "build.json"
    source = json.loads(metadata.read_text()) if metadata.exists() else {}
    workflow = source.get("path")
    check(workflow == ".github/workflows/stage2.yml", "R4/R5 stage 2 release required")
    check("practice" not in source, "R4/R5 practice build")
    if run:
        check(run.get("workflowName") == "stage2" and source.get("id") == run["databaseId"]
              and source.get("head_sha") == run["headSha"], "R4/R5 package source")
        if history_of(run):
            for part, attempt in (("test", tested), ("features", tested_attempt(directory, "features.json"))):
                for fault in attempts.faults(host, history_of(run), source.get("attempt"), attempt, part):
                    check(False, "R4/R5 package attempt", f"({fault})")
    if not source:
        if run and run.get("workflowName") == "stage1":
            return "Stage 1 workflow (unverified)"
        return "Unverified"
    check(source.get("host") == host, "R4/R5 package host")
    check(source.get("compiler") == digest, "R4/R5 compiler digest")
    archive = (directory / "archive.sha256").read_text().strip()
    check(SHA.fullmatch(archive) and source.get("archive") == archive, "R4/R5 archive digest")
    if workflow == ".github/workflows/stage1.yml":
        return "Stage 1 workflow (diagnostic)"
    if workflow != ".github/workflows/stage2.yml":
        return "Unknown workflow"
    return "Stage 2, IR PGO" + ("" if host.endswith("windows") else " + ThinLTO")


def host_scores(host, directory, gate, run):
    def check(ok, measure, detail=""):
        gate.check(ok, measure, detail, host)

    check((directory / "host").read_text().strip() == host, "wrong host")
    compiles = json.loads((directory / "compiles.json").read_text())
    counts, times = [], []
    for corpus, count in CORPORA.items():
        hashes = compiles[corpus]["hashes"]
        valid = [p for p in hashes.values() if "mismatch" not in p and SHA.fullmatch(p["tonic"]) and SHA.fullmatch(p["clang"])]
        equal = sum(p["tonic"] == p["clang"] and "separator" not in p for p in valid)
        separator = sum(p["tonic"] != p["clang"] and "separator" in p for p in valid)
        check(not separator or host.endswith("-windows"), f"R3 {corpus} separator rule off Windows")
        counts.append(f"{equal + separator}/{count}" + (f" ({separator} by separator rule)" if separator else ""))
        check(equal + separator == len(hashes) == count, f"R3 {corpus} objects")
        samples = compiles[corpus].get("times", {})
        t, c = samples.get("tonic"), samples.get("clang")
        valid = positive(t) and positive(c) and len(t) == len(c)
        check(valid, f"R4 {corpus} samples")
        if not valid:
            times.append("invalid samples")
            continue
        ratio = median([a / b for a, b in zip(t, c)])
        t, c = median(t), median(c)
        times.append(f"{t:.2f}/{c:.2f} ({100*(ratio-1):+.1f}%)")
        check(ratio <= 1.03, f"R4 {corpus} time")
    startup, startup_ms = [], {}
    for name in ("tonic", "clang"):
        samples = compiles.get("startup_ms", {}).get(name, [])
        valid = positive(samples) and len(samples) == 31
        check(valid, f"R4 {name} startup samples")
        if valid:
            startup_ms[name] = median(samples)
            startup.append(f"{startup_ms[name]:.2f}")
        elif name == "tonic" and "version_ms" in compiles:
            # Old artifacts recorded only tonic's median. Keep it visible.
            startup.append(f"{compiles['version_ms']:.2f}")
        else:
            startup.append("invalid" if samples else "missing")
    if len(startup_ms) == 2:
        check(startup_ms["tonic"] <= startup_ms["clang"], "R4 startup slower than upstream Clang")
    hashes, native, rejected, support = {}, set(), set(), []
    for suite in ("programs", "asan", "tsan", "ubsan", "tsan-negative"):
        values, passed, negative = suite_results(directory, suite, check)
        rejected.update(negative)
        if suite == "tsan-negative":
            continue
        hashes[suite] = values
        if suite != "programs":
            expected = SANITIZERS[suite]
            native.update((suite, *key) for key in passed & expected)
            here = {key for key in EXPECTED[suite] if on_host(key[0], host)}
            check(here <= passed, f"R6 {suite} on this host", shortfall(passed, here))
            support.append(f"{len(expected & values.keys())}/{len(expected)}")
    pairs = sum(all((target, p) in hashes["programs"] for p in PROGRAMS) for target in TARGETS)
    check(pairs == len(TARGETS), "R1 release targets")
    runs, built_runs, seen = set(), set(), set()
    for line in (directory / "runs.txt").read_text().splitlines():
        cols = line.split()
        key = tuple(cols[:2])
        ok = key in RUNS and key not in seen and cols[2:] in (["passed"], ["built"])
        if key in CURRENT_RUNS:
            check(ok, "R1 current execution", "of " + " ".join(key))
        seen.add(key)
        runs.discard(key)
        built_runs.discard(key)
        if ok:
            (runs if cols[2] == "passed" else built_runs).add(key)
    here = {key for key in CURRENT_RUNS if key[0] in WASM or on_host(key[0], host)}
    check(CURRENT_RUNS <= seen, "R1 current execution coverage")
    check(here <= runs, "R1 current execution on this host", shortfall(runs, here))
    other_runs = RUNS - CURRENT_RUNS
    check(other_runs <= runs | built_runs, "R1 other execution", shortfall(runs | built_runs, other_runs))

    sizes = read_sizes(directory)
    archive, installed = sizes.get("archive"), sizes.get("installed")
    limit = {"macos": 55, "linux": 58, "windows": 102}[host.split("-")[1]]
    measured = positive([archive, installed])
    check(measured, "R5 sizes")
    if measured:
        check(archive <= limit * 1_000_000, "R5 archive")
        check(installed <= 430_000_000, "R5 installed")
    largest = sizes.get("largest", {})
    valid_sizes = (measured and isinstance(largest, dict) and len(largest) == 15
                   and all(type(size) is int and size > 0 for size in largest.values())
                   and sum(largest.values()) <= installed)
    check(valid_sizes, "R5 largest files")
    components, complete, code, update_errors = validate_logs(directory)
    expected, context_errors = expected_evidence(directory)
    tested = tested_attempt(directory)
    if run and tested:
        expected["attempt"] = str(tested)
    evidence_errors = context_errors + validate_evidence(directory, expected)
    for message in update_errors + evidence_errors:
        check(False, "R7 update checks", f"({message})")

    matrix = json.loads((directory / "matrix.json").read_text())
    values = matrix["targets"]
    built = {t: tests for t, tests in values.items() if tests.keys() == cases(t)
             and all(valid_hashes(p, test.get("sha256", [])) and "error" not in test for p, test in tests.items())}
    glibc = {t: test for t, test in matrix["glibc"].items() if SHA.fullmatch(test.get("sha256", "")) and "error" not in test}
    tools = {t for t, error in matrix["tools"].items() if error == ""}
    cache = matrix["cache"]
    check(CURRENT <= built.keys(), "R1 current targets", shortfall(built.keys(), CURRENT))
    check(CURRENT_GLIBC <= glibc.keys(), "R1 current glibc", shortfall(glibc.keys(), CURRENT_GLIBC))
    for measure, got, wanted in (("R1 other targets", built, TRIPLES.keys() - CURRENT),
                                 ("R1 other glibc", glibc, GLIBC - CURRENT_GLIBC)):
        check(wanted <= got.keys(), measure, shortfall(got.keys(), wanted))
    check(tools == TOOLS == matrix["tools"].keys(), "R1 tools")
    check(not matrix["prebuilt"], "R1 prebuilt")
    check(cache["cold"] == cache["warm"] == "" and cache["pieces"] == cache["reused"] > 0, "R1 cache")
    hashes["target"], hashes["glibc"] = built, glibc
    digest = (directory / "tonic.sha256").read_text().strip()
    rows = {
        "R1 current targets built": f"{len(built.keys() & CURRENT)}/{len(CURRENT)}",
        "R1 targets built": f"{len(built.keys() & TRIPLES.keys())}/{len(TRIPLES)}",
        "R1 glibc versions linked": f"{len(glibc.keys() & GLIBC)}/{len(GLIBC)}",
        "R1 tools exercised": f"{len(tools & TOOLS)}/{len(TOOLS)}",
        "R1 shipped / generated / reused pieces": f"{len(matrix['prebuilt'])} / {cache['pieces']} / {cache['reused']}",
        "R1 release host targets built": f"{pairs}/6",
        "R1 outputs executed successfully": f"{len(runs)}/{len(RUNS)}",
        "R2 program rows built": f"{len(hashes['programs'].keys() & EXPECTED['programs'])}/{len(EXPECTED['programs'])}",
        "R2 UBSan rows built (incl. macOS 11)": f"{len(hashes['ubsan'].keys() & EXPECTED['ubsan'])}/{len(EXPECTED['ubsan'])}",
        "R3 equal objects, SQLite / C++ / real": " · ".join(counts),
        "R4/R5 package": package_source(host, directory, digest, run, check, tested),
        "Attempt of the build / package / tests / features": attempts.newest(host, history_of(run)) if run and history_of(run) else "unknown",
        "R4 SQLite (s)": times[0],
        "R4 C++ tools (s)": times[1],
        "R4 real (s)": times[2],
        "R4 tonic / Clang --version (ms)": " / ".join(startup),
        "R5 archive / installed (MB)": f"{archive/1e6:.2f} / {installed/1e6:.2f}" if measured else "not measured",
        "R6 ASan / TSan / UBSan built without failures": " · ".join(support),
        "R6 unsupported pairs rejected": f"{len(rejected)}/{sum(map(len, REJECTIONS.values()))}",
        "R7 update checks": f"{len(COMPONENTS & set(components))}/10, exit {code}",
        "R3/R4 upstream": baseline(host, (directory / "baseline.txt").read_text().strip(), check),
    }
    updated = complete and code == 0 and not evidence_errors
    return rows, runs, native, updated, hashes, largest if valid_sizes else {}


def parse_utc(text):
    if not isinstance(text, str):
        raise ValueError("missing timestamp")
    return datetime.fromisoformat(text.replace("Z", "+00:00"))


def minutes(start, end):
    return (parse_utc(end) - parse_utc(start)).total_seconds() / 60


def build_scores(run_file, run, directories, gate, live=False):
    builds = {host: {} for host in HOSTS}
    durations, twelve = [], []
    pairs = set()

    run_id = run.get("databaseId")
    head_sha = run.get("headSha")
    history = history_of(run)
    gate.check(history, "R7 build run attempt", "(run.json does not list the jobs of every attempt)")
    repeated = attempts.repeated(history) if history else []
    if repeated:
        print("Jobs that ran more than once:\n")
        for line in repeated:
            print("-", line)
        print()
    if type(run_id) is not int or not isinstance(head_sha, str) or not re.fullmatch("[0-9a-f]{40}", head_sha):
        gate.check(False, "R7 build run identity")

    for job in run.get("jobs", []):
        if not isinstance(job, dict):
            gate.check(False, "R7 malformed build job")
            continue
        name = job.get("name")
        if not isinstance(name, str):
            gate.check(False, "R7 malformed build job")
            continue
        name = name.rsplit(" / ", 1)[-1]
        if not name.startswith("build ("):
            continue
        match = re.fullmatch(r"build \(([^,]+), ([^,]+), ([^)]+)\)", name)
        if not match:
            gate.check(False, "R7 malformed build job")
            continue
        builder, target, runner = [part.strip() for part in match.groups()]
        if (builder, target) not in ALLOWED_BUILDERS or not runner:
            gate.check(False, "R7 invalid stage 2 result", f"{builder} → {target}")
            continue
        if (builder, target) in pairs:
            gate.check(False, "R7 duplicate stage 2 build", f"{builder} → {target}")
            continue
        pairs.add((builder, target))
        if job.get("status") != "completed" or job.get("conclusion") != "success":
            gate.check(False, "R7 incomplete build", f"{builder} → {target}")
        directory = directories.get(target)
        if directory is None or not directory.is_dir():
            gate.check(False, "R7 missing stage 2 result", f"{builder} → {target}")
            continue
        try:
            digest = (directory / "tonic.sha256").read_text().strip()
        except OSError:
            digest = ""
        if not SHA.fullmatch(digest):
            gate.check(False, "R7 invalid stage 2 result", f"{builder} → {target}")
            digest = ""
        try:
            manifest = json.loads((directory / "build.json").read_text())
            archive = (directory / "archive.sha256").read_text().strip()
            manifest_ok = (isinstance(manifest, dict)
                           and manifest.get("path") == ".github/workflows/stage2.yml"
                           and manifest.get("id") == run_id
                           and manifest.get("head_sha") == head_sha
                           and manifest.get("host") == target
                           and manifest.get("builder") == builder
                           and manifest.get("compiler") == digest
                           and manifest.get("archive") == archive and SHA.fullmatch(archive))
        except (OSError, ValueError, TypeError):
            manifest_ok = False
        if not manifest_ok:
            gate.check(False, "R7 build manifest", f"{builder} → {target}")
        steps = [step for step in job.get("steps", [])
                 if isinstance(step, dict) and step.get("name") == f"Cross-compile for {target}"]
        if len(steps) != 1:
            gate.check(False, "R7 cross step", f"{builder} → {target}")
            continue
        step = steps[0]
        if step.get("conclusion") != "success":
            gate.check(False, "R7 cross step", f"{builder} → {target}")
        try:
            seconds = minutes(step["startedAt"], step["completedAt"]) * 60
            if not math.isfinite(seconds) or seconds <= 0:
                raise ValueError
        except (KeyError, TypeError, ValueError):
            gate.check(False, "R7 invalid stage 2 timing", f"{builder} → {target}")
            continue
        job_id = job.get("databaseId")
        count = None
        if type(job_id) is int:
            try:
                text = (run_file.parent / f"cores-{job_id}").read_text().strip()
            except OSError:
                text = ""
            if re.fullmatch(r"[1-9][0-9]*", text):
                count = int(text)
        if count is None:
            gate.check(False, "R7 missing compile job count", f"for {builder}")
        else:
            if count == 12:
                twelve.append(seconds)
            durations.append(f"{builder} → {target} {seconds/60:.1f} min ({count} jobs)")
        builds[target][builder] = digest
    for builder, target in sorted(ALLOWED_BUILDERS - pairs):
        gate.check(False, "R7 missing build", f"{builder} → {target}")
    if not twelve or max(twelve) > 900:
        gate.check(False, "R7 stage 2 time on 12 jobs")
    try:
        created = parse_utc(run.get("createdAt"))
    except (TypeError, ValueError):
        created = None
        gate.check(False, "R7 CI time")
    if live:
        now = datetime.now(timezone.utc)
        if run.get("conclusion"):
            gate.check(False, "R7 live conclusion")
        elapsed = None
        if created is not None:
            elapsed = (now - created).total_seconds() / 60
            gate.check(0 < elapsed <= 60, "R7 live CI time")
        outcomes = []
        for job in run.get("jobs", []):
            if not isinstance(job, dict):
                continue
            conclusion = job.get("conclusion")
            status = job.get("status") or ("completed" if conclusion else "unknown")
            outcomes.append(f"{job.get('name', 'unknown')}={conclusion or status}")
            if (conclusion or status == "completed") and conclusion != "success":
                gate.check(False, "R7 live failed dependency", job.get('name', 'unknown'))
        elapsed_text = f"{elapsed:.1f}" if elapsed is not None else "unknown"
        print(f"Live check at {now.strftime('%Y-%m-%dT%H:%M:%SZ')} of build {run_id} at "
              f"{str(head_sha)[:12]} elapsed {elapsed_text} min since {run.get('createdAt')} "
              f"(conclusion null; final CI time pending).\n")
        if outcomes:
            print("Predecessor outcomes: " + "; ".join(outcomes) + ".\n")
    else:
        try:
            duration = minutes(run.get("createdAt"), run.get("updatedAt"))
        except (TypeError, ValueError):
            duration = None
        gate.check(run.get("conclusion") == "success", "R7 CI conclusion")
        gate.check(duration is not None and 0 < duration <= 60, "R7 CI time")
        if duration is not None:
            print(f"Build {run_id} at {str(head_sha)[:12]} took {duration:.1f} min "
                  f"({run.get('conclusion') or 'running'}).\n")
    if durations:
        print("R7 stage 2 times for uninterrupted builds were " + ", ".join(durations) + ".\n")
    if run.get("workflowName") == "stage1":
        print("Stage 1 workflow diagnostics include native bootstrap and cross-built compilers. "
              "Cross-build timings include tar creation.\n")


def measure_sizes(archive, tree):
    files = {f.relative_to(tree).as_posix(): f.stat().st_size
             for f in tree.rglob("*") if f.is_file() and not f.is_symlink()}
    largest = sorted(files.items(), key=lambda item: (-item[1], item[0]))[:15]
    return {"archive": archive.stat().st_size, "installed": sum(files.values()), "largest": dict(largest)}


def print_sizes(inventories):
    hosts = [host for host, files in inventories.items() if files and not host.endswith("-windows")]
    if not hosts:
        return
    names = set().union(*(inventories[host] for host in hosts))
    print("<details><summary>R5 largest 15 files per Linux and macOS archive, in installed bytes</summary>\n")
    print("| File |", " | ".join(hosts), "|")
    print("|---|" + "---:|" * len(hosts))

    def order(name):
        return -max(inventories[h].get(name, 0) for h in hosts), name

    for name in sorted(names, key=order):
        sizes = [f"{inventories[h][name]:,}" if name in inventories[h] else "outside top 15" for h in hosts]
        print(f"| `{name}` |", " | ".join(sizes), "|")
    print("\n</details>\n")


def report(directories, run_file, summary, live=False):
    gate = Gate()
    check = gate.check
    scores, matrices, inventories = {}, [], {}
    executed, sanitizers = set(), set()
    updates = 0
    run = None
    if run_file:
        try:
            run = json.loads(run_file.read_text())
        except (OSError, ValueError):
            check(False, "R2/R7 invalid build run")
    for host, directory in directories.items():
        try:
            scores[host], runs, native, updated, hashes, inventories[host] = host_scores(host, directory, gate, run)
        except (OSError, KeyError, ValueError, TypeError) as exc:
            check(False, "invalid measurement", f"({exc})", host)
            continue
        executed |= runs
        sanitizers |= native
        updates += updated
        matrices.append(hashes)
    print("## tonic scoreboard\n")
    if summary:
        missing = set(HOSTS) - scores.keys()
        check(not missing, "missing scoreboard results", "for " + ", ".join(sorted(missing)))
        if run_file and run is not None:
            build_scores(run_file, run, {h: directories[h] for h in scores}, gate, live)
        elif not run_file:
            check(False, "R2/R7 missing stage 2 and CI measurements")
    if scores:
        print("| Measure |", " | ".join(scores), "|")
        print("|---|" + "---:|" * len(scores))
        for row in next(iter(scores.values())):
            print("|", row, "|", " | ".join(host[row] for host in scores.values()), "|")
        print()
    tool_outputs, tool_upstream = {}, set()
    for host in scores:
        tools = directories[host] / "tools.txt"
        lines = tools.read_text().splitlines() if tools.exists() else []
        tool_outputs[host] = {line for line in lines if line.startswith(("tonic.lib ", "tonic2.lib ", "objcopy.o "))}
        if "upstream equal" in lines:
            tool_upstream.add(host)
        check(len(tool_outputs[host]) == 3 and all(SHA.fullmatch(line.split()[1]) for line in tool_outputs[host]),
              "R1 tool outputs", host=host)
    if summary and matrices:
        print_sizes(inventories)
        check(len(set(map(frozenset, tool_outputs.values()))) == 1, "R1 tool output identity")
        check(UPSTREAM_TOOL_HOSTS <= tool_upstream, "R1 tool output upstream")
        equal = {}
        for suite, expected in {**EXPECTED, "target": TRIPLES, "glibc": GLIBC}.items():
            matches = sum(all(k in m[suite] and m[suite][k] == matrices[0][suite][k] for m in matrices)
                          for k in expected)
            equal[suite] = f"{matches}/{len(expected)}"
            current = {"target": CURRENT, "glibc": CURRENT_GLIBC}.get(suite, expected)
            different = {key for key in expected if len({str(m[suite][key]) for m in matrices if key in m[suite]}) > 1}
            partial = {key for key in expected if not all(key in m[suite] for m in matrices)}
            check(not (different | partial) & current, f"R2 {suite} identity")
            if suite == "target":
                check(not different - current, "R2 other target identity")
            elif suite == "glibc":
                check(not different - current, "R2 glibc identity")
            if suite in ("target", "glibc"):
                other = set(expected) - current
                check(not partial - current, f"R2 other {suite} coverage", shortfall(other - partial, other))
        ubsan = SANITIZERS["ubsan"]
        matched = sum(all(k in m["ubsan"] and m["ubsan"][k] == matrices[0]["ubsan"][k] for m in matrices)
                      for k in ubsan)
        for suite in ("asan", "tsan"):
            for key in sorted(EXPECTED[suite]):
                if "macos" not in key[0]:
                    continue
                by_host = {h: m[suite][key] for h, m in zip(scores, matrices) if key in m[suite]}
                if (len(by_host) == len(HOSTS) and
                        any(by_host[h] != by_host[HOSTS[0]] for h in HOSTS if h.endswith("windows"))):
                    check(False, f"R2 {suite} identity", f"of {key[0]} {key[1]} differs on Windows hosts. "
                          "GetModuleFileNameW supplies a drive-qualified install path in the Mach-O rpath "
                          "(Windows/Path.inc:207-237).")
        other = RUNS - CURRENT_RUNS
        wanted = {(suite, *key) for suite, keys in SANITIZERS.items() for key in keys}
        check(CURRENT_RUNS <= executed, "R1 current runtime coverage", shortfall(executed, CURRENT_RUNS))
        check(other <= executed, "R1 other runtime coverage", shortfall(executed, other))
        check(wanted <= sanitizers, "R6 runtime coverage", shortfall(sanitizers, wanted))
        total = sum(len(m["target"].keys() & TRIPLES.keys()) for m in matrices)
        print(f"R1 built {total}/{len(TRIPLES)*len(HOSTS)} pairs and ran {len(executed)}/{len(RUNS)} distinct checks. "
              f"R2 across {len(scores)}/6 reporting hosts matched {equal['target']} targets, {equal['glibc']} glibc versions, "
              f"{equal['programs']} program rows, {matched}/{len(ubsan)} UBSan ({equal['ubsan']} including macOS 11), "
              f"{equal['asan']} ASan and {equal['tsan']} TSan rows. "
              f"R1 dlltool, lib and objcopy outputs matched upstream on {len(tool_upstream & UPSTREAM_TOOL_HOSTS)}/3 hosts with LLVM binaries. "
              f"R6 ran {len(sanitizers)}/{len(wanted)} supported checks. R7 reproduced updates on {updates}/6 hosts.\n")
    print("R1 includes hosted, WASI and freestanding targets. The cache probe builds x86_64-linux-musl C++ twice.\n")
    print("R4 shows median tonic / Clang seconds for -O2 -c targeting x86_64-linux-musl and the median of the paired tonic / Clang ratios over alternating trials (10 for SQLite and C++, 5 for real projects). "
          "On each host tonic’s median --version time must be no slower than upstream Clang’s. R5 uses decimal MB. "
          "The host artifacts include full hashes, flags, raw samples and baseline provenance.\n")
    for title, messages in (("Failed checks", gate.failed), ("Not required for the release", gate.unmet)):
        if messages:
            print(f"{title}\n")
            for message in sorted(messages):
                print("-", message)
                print(f"{title}: {message}", file=sys.stderr)
            print()
    return bool(gate.failed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("run", type=Path, nargs="?")
    parser.add_argument("--measure", nargs=2, type=Path)
    parser.add_argument("--live", action="store_true")
    args = parser.parse_args()
    if args.measure:
        archive, tree = args.measure
        sizes = measure_sizes(archive, tree)
        (args.directory / "sizes.json").write_text(json.dumps(sizes))
        paths = {(args.directory / "host").read_text().strip(): args.directory}
    else:
        paths = {h: args.directory / ("results-" + h) for h in HOSTS}
        paths = {h: d for h, d in paths.items() if (d / "host").is_file()}
    sys.exit(report(paths, args.run, not args.measure, args.live))
