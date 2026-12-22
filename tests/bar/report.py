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

UPSTREAM_TOOL_HOSTS = {"x86_64-linux", "aarch64-linux", "aarch64-windows"}
HOSTS = ["aarch64-macos", "x86_64-macos", "aarch64-linux", "x86_64-linux", "aarch64-windows", "x86_64-windows"]
BUILDERS = {"aarch64-macos": "aarch64-macos", "x86_64-macos": "aarch64-macos",
            "aarch64-linux": "aarch64-linux", "x86_64-linux": "x86_64-linux",
            "aarch64-windows": "aarch64-windows", "x86_64-windows": "x86_64-windows"}
ALLOWED_BUILDERS = {(builder, host) for host, builder in BUILDERS.items()}
TARGETS = [h + {"macos": "", "linux": "-musl", "windows": "-gnu"}[h.split("-")[1]] for h in HOSTS]
UBSAN = TARGETS + ["x86_64-linux-gnu.2.28", "aarch64-linux-gnu.2.38"]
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
TOOLS = set("cc c++ ld.lld ld64.lld lld-link wasm-ld ar ranlib objcopy rc dlltool lib".split())
WASM = {"wasm32-freestanding", "wasm64-freestanding"}
MAC11 = "aarch64-macos.11.0"
LIBRARIES = ["x86_64-linux-musl", "aarch64-linux-musl", "x86_64-linux-gnu", "aarch64-linux-gnu"]
EXPECTED = {
    "programs": ({(t, p) for t in UBSAN + [MAC11] + LIBRARIES[2:] for p in PROGRAMS}
                 | {(t, "library") for t in LIBRARIES} | {(t, "wasm") for t in WASM}),
    "ubsan": {(t, p) for t in UBSAN + [MAC11] for p in ("c", "cxx")},
    "asan": {(t, p) for t in UBSAN if t != "aarch64-windows-gnu" for p in ("c", "cxx")},
    "tsan": {(t, p) for t in UBSAN if "windows" not in t for p in ("c", "cxx")},
}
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


def valid_hashes(name, hashes):
    if isinstance(hashes, str):
        hashes = [hashes]
    return len(hashes) == {"library": 3, "wasm": 2}.get(name, 1) and all(map(SHA.fullmatch, hashes))


def suite_results(directory, suite, check):
    hashes, passed, rejected = {}, set(), set()
    seen = set()
    for line in (directory / (suite + ".txt")).read_text().splitlines():
        cols = line.split()
        if len(cols) < 3:
            check(False, f"invalid {suite} result")
            continue
        key = tuple(cols[:2])
        check(key not in seen, f"duplicate {suite} result")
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
        check(hashes.keys() == EXPECTED[suite], f"R2 {suite} digests")
        if suite != "programs":
            check(hashes.keys() == EXPECTED[suite], f"R6 {suite} support")
    check(seen == hashes.keys() | rejected, f"invalid {suite} status or digest")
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


def package_source(host, directory, digest, run, check):
    metadata = directory / "build.json"
    source = json.loads(metadata.read_text()) if metadata.exists() else {}
    workflow = source.get("path")
    check(workflow == ".github/workflows/stage2.yml", "R4/R5 stage 2 release required")
    check("practice" not in source, "R4/R5 practice build")
    if run:
        check(run.get("workflowName") == "stage2" and source.get("id") == run["databaseId"]
              and source.get("head_sha") == run["headSha"], "R4/R5 package source")
        check(type(source.get("attempt")) is int and source.get("attempt") == run.get("attempt"),
              "R4/R5 package attempt")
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


def host_scores(host, directory, errors, unmet, run):
    def check(ok, message):
        if not ok:
            errors.add(f"{host} {message}")

    def inform(ok, message):
        if not ok:
            unmet.add(f"{host} {message}")

    check((directory / "host").read_text().strip() == host, "wrong host")
    compiles = json.loads((directory / "compiles.json").read_text())
    counts, times = [], []
    for corpus, count in [("sqlite", 1), ("cxx", 9), ("real", 125)]:
        hashes = compiles[corpus]["hashes"]
        valid = [p for p in hashes.values() if "mismatch" not in p and SHA.fullmatch(p["tonic"]) and SHA.fullmatch(p["clang"])]
        equal = sum(p["tonic"] == p["clang"] and "separator" not in p for p in valid)
        separator = sum(p["tonic"] != p["clang"] and "separator" in p for p in valid)
        check(not separator or host.endswith("-windows"), f"R3 {corpus} separator rule off Windows")
        counts.append(f"{equal + separator}/{count}" + (f" ({separator} by separator rule)" if separator else ""))
        check(equal + separator == len(hashes) == count, f"R3 {corpus} objects")
        samples = compiles[corpus]["times"]
        t, c = samples["tonic"], samples["clang"]
        if not t or len(t) != len(c) or not all(math.isfinite(x) and x > 0 for x in t + c):
            check(False, f"R4 {corpus} samples")
            times.append("invalid samples")
            continue
        ratio = median([a / b for a, b in zip(t, c)])
        t, c = median(t), median(c)
        times.append(f"{t:.2f}/{c:.2f} ({100*(ratio-1):+.1f}%)")
        inform(ratio <= 1.03, f"R4 {corpus} time")
    startup, startup_ms = [], {}
    for name in ("tonic", "clang"):
        samples = compiles.get("startup_ms", {}).get(name, [])
        valid = len(samples) == 31 and all(math.isfinite(x) and x > 0 for x in samples)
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
        inform(startup_ms["tonic"] <= startup_ms["clang"], "R4 startup slower than upstream Clang")
    hashes, native, rejected, support = {}, set(), set(), []
    for suite in ("programs", "asan", "tsan", "ubsan", "tsan-negative"):
        values, passed, negative = suite_results(directory, suite, check)
        rejected.update(negative)
        if suite == "tsan-negative":
            continue
        hashes[suite] = values
        if suite != "programs":
            expected = {key for key in EXPECTED[suite] if key[0] != MAC11}
            native.update((suite, *key) for key in passed & expected)
            support.append(f"{len(expected & values.keys())}/{len(expected)}")
    pairs = sum(all((target, p) in hashes["programs"] for p in PROGRAMS) for target in TARGETS)
    check(pairs == len(TARGETS), "R1 release targets")
    runs = set()
    seen = set()
    for line in (directory / "runs.txt").read_text().splitlines():
        cols = line.split()
        key = tuple(cols[:2])
        check(key in RUNS and key not in seen and cols[2:] in (["passed"], ["built"], ["failed"], ["missing"]), "R1 execution")
        (check if key in CURRENT_RUNS else inform)(cols[2:] in (["passed"], ["built"]), "R1 execution of " + " ".join(key))
        seen.add(key)
        if cols[2:] == ["passed"] and key in RUNS:
            runs.add(key)

    sizes = json.loads((directory / "sizes.json").read_text())
    limit = {"macos": 55, "linux": 58, "windows": 102}[host.split("-")[1]]
    check(sizes["archive"] > 0 and sizes["installed"] > 0, "R5 sizes")
    inform(sizes["archive"] <= limit * 1_000_000, "R5 archive")
    inform(sizes["installed"] <= 430_000_000, "R5 installed")
    largest = sizes.get("largest", {})
    valid_sizes = (isinstance(largest, dict) and len(largest) == 15
                   and all(type(size) is int and size > 0 for size in largest.values())
                   and sum(largest.values()) <= sizes["installed"])
    check(valid_sizes, "R5 largest files")
    components, complete, code, update_errors = validate_logs(directory)
    expected, context_errors = expected_evidence(directory)
    evidence_errors = context_errors + validate_evidence(directory, expected)
    for message in update_errors + evidence_errors:
        check(False, message)

    matrix = json.loads((directory / "matrix.json").read_text())
    values = matrix["targets"]
    built = {t: tests for t, tests in values.items() if tests.keys() == cases(t)
             and all(valid_hashes(p, test.get("sha256", [])) and "error" not in test for p, test in tests.items())}
    glibc = {t: test for t, test in matrix["glibc"].items() if SHA.fullmatch(test.get("sha256", "")) and "error" not in test}
    tools = {t for t, error in matrix["tools"].items() if error == ""}
    cache = matrix["cache"]
    check(values.keys() == TRIPLES.keys(), "R1 targets measured")
    check(matrix["glibc"].keys() == GLIBC, "R1 glibc versions measured")
    check(CURRENT <= built.keys(), "R1 current targets")
    check(CURRENT_GLIBC <= glibc.keys(), "R1 current glibc")
    inform(built.keys() == TRIPLES.keys(), "R1 targets")
    inform(glibc.keys() == GLIBC, "R1 glibc")
    check(tools == TOOLS == matrix["tools"].keys(), "R1 tools")
    check(not matrix["prebuilt"], "R1 prebuilt")
    check(cache["cold"] == cache["warm"] == "" and cache["pieces"] == cache["reused"] > 0, "R1 cache")
    check(CURRENT_RUNS <= seen, "R1 current execution coverage")
    inform(seen == RUNS, "R1 execution coverage")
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
        "R2 program rows built": f"{len(hashes['programs'].keys() & EXPECTED['programs'])}/50",
        "R2 UBSan rows built (incl. macOS 11)": f"{len(hashes['ubsan'].keys() & EXPECTED['ubsan'])}/18",
        "R3 equal objects, SQLite / C++ / real": " · ".join(counts),
        "R4/R5 package": package_source(host, directory, digest, run, check),
        "R4 SQLite (s)": times[0],
        "R4 C++ tools (s)": times[1],
        "R4 real (s)": times[2],
        "R4 tonic / Clang --version (ms)": " / ".join(startup),
        "R5 archive / installed (MB)": f"{sizes['archive']/1e6:.2f} / {sizes['installed']/1e6:.2f}",
        "R6 ASan / TSan / UBSan built without failures": " · ".join(support),
        "R6 unsupported pairs rejected": f"{len(rejected)}/6",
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


def build_scores(run_file, run, directories, scores, errors, unmet, live=False):
    builds = {host: {} for host in HOSTS}
    durations, twelve = [], []
    pairs = set()

    attempt = run.get("attempt")
    run_id = run.get("databaseId")
    head_sha = run.get("headSha")
    if type(attempt) is not int or attempt < 1:
        errors.add("R7 build run attempt")
    if type(run_id) is not int or not isinstance(head_sha, str) or not re.fullmatch("[0-9a-f]{40}", head_sha):
        errors.add("R7 build run identity")

    for job in run.get("jobs", []):
        if not isinstance(job, dict):
            errors.add("R7 malformed build job")
            continue
        name = job.get("name")
        if not isinstance(name, str):
            errors.add("R7 malformed build job")
            continue
        name = name.rsplit(" / ", 1)[-1]
        if not name.startswith("build ("):
            continue
        match = re.fullmatch(r"build \(([^,]+), ([^,]+), ([^)]+)\)", name)
        if not match:
            errors.add("R7 malformed build job")
            continue
        builder, target, runner = [part.strip() for part in match.groups()]
        if (builder, target) not in ALLOWED_BUILDERS or not runner:
            errors.add(f"invalid stage 2 result {builder} → {target}")
            continue
        if (builder, target) in pairs:
            errors.add(f"duplicate stage 2 build {builder} → {target}")
            continue
        pairs.add((builder, target))
        if job.get("status") != "completed" or job.get("conclusion") != "success":
            errors.add(f"R7 incomplete build {builder} → {target}")
        directory = directories.get(target)
        if directory is None or not directory.is_dir():
            errors.add(f"missing stage 2 result {builder} → {target}")
            continue
        try:
            digest = (directory / "tonic.sha256").read_text().strip()
        except OSError:
            digest = ""
        if not SHA.fullmatch(digest):
            errors.add(f"invalid stage 2 result {builder} → {target}")
            digest = ""
        try:
            manifest = json.loads((directory / "build.json").read_text())
            archive = (directory / "archive.sha256").read_text().strip()
            manifest_ok = (isinstance(manifest, dict)
                           and manifest.get("path") == ".github/workflows/stage2.yml"
                           and manifest.get("id") == run_id
                           and manifest.get("head_sha") == head_sha
                           and manifest.get("attempt") == attempt
                           and manifest.get("host") == target
                           and manifest.get("builder") == builder
                           and manifest.get("compiler") == digest
                           and manifest.get("archive") == archive and SHA.fullmatch(archive))
        except (OSError, ValueError, TypeError):
            manifest_ok = False
        if not manifest_ok:
            errors.add(f"R7 build manifest {builder} → {target}")
        steps = [step for step in job.get("steps", [])
                 if isinstance(step, dict) and step.get("name") == f"Cross-compile for {target}"]
        if len(steps) != 1:
            errors.add(f"R7 cross step {builder} → {target}")
            continue
        step = steps[0]
        if step.get("conclusion") != "success":
            errors.add(f"R7 cross step {builder} → {target}")
        try:
            seconds = minutes(step["startedAt"], step["completedAt"]) * 60
            if not math.isfinite(seconds) or seconds <= 0:
                raise ValueError
        except (KeyError, TypeError, ValueError):
            errors.add(f"invalid stage 2 timing {builder} → {target}")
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
            errors.add(f"R7 missing compile job count for {builder}")
        else:
            if count == 12:
                twelve.append(seconds)
            durations.append(f"{builder} → {target} {seconds/60:.1f} min ({count} jobs)")
        builds[target][builder] = digest
    for builder, target in sorted(ALLOWED_BUILDERS - pairs):
        errors.add(f"R7 missing build {builder} → {target}")
    if not twelve or max(twelve) > 900:
        unmet.add("R7 stage 2 time on 12 jobs")
    try:
        created = parse_utc(run.get("createdAt"))
    except (TypeError, ValueError):
        created = None
        errors.add("R7 CI time or conclusion")
    if live:
        now = datetime.now(timezone.utc)
        if run.get("conclusion") is not None:
            errors.add("R7 live conclusion")
        elapsed = None
        if created is not None:
            elapsed = (now - created).total_seconds() / 60
            if elapsed <= 0:
                errors.add("R7 live CI start")
            elif elapsed > 60:
                unmet.add("R7 live CI time")
        outcomes = []
        for job in run.get("jobs", []):
            if not isinstance(job, dict):
                continue
            conclusion = job.get("conclusion")
            status = job.get("status") or ("completed" if conclusion else "unknown")
            outcomes.append(f"{job.get('name', 'unknown')}={conclusion or status}")
            if conclusion is not None and conclusion != "success":
                errors.add(f"R7 live failed dependency {job.get('name', 'unknown')}")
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
            errors.add("R7 CI time or conclusion")
        if duration is None or duration <= 0 or run.get("conclusion") != "success":
            errors.add("R7 CI time or conclusion")
        elif duration > 60:
            unmet.add("R7 CI time")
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
    errors, unmet = set(), set()
    scores, matrices, inventories = {}, [], {}
    executed, sanitizers = set(), set()
    updates = 0
    run = None
    if run_file:
        try:
            run = json.loads(run_file.read_text())
        except (OSError, ValueError):
            errors.add("R2/R7 invalid build run")
    for host, directory in directories.items():
        try:
            scores[host], runs, native, updated, hashes, inventories[host] = host_scores(host, directory, errors, unmet, run)
        except (OSError, KeyError, ValueError, TypeError) as exc:
            errors.add(f"{host} invalid measurement ({exc})")
            continue
        executed |= runs
        sanitizers |= native
        updates += updated
        matrices.append(hashes)
    print("## tonic scoreboard\n")
    if summary:
        missing = set(HOSTS) - scores.keys()
        if missing:
            errors.add("missing scoreboard results for " + ", ".join(sorted(missing)))
        if run_file and run is not None:
            build_scores(run_file, run, {h: directories[h] for h in scores}, scores, errors, unmet, live)
        elif not run_file:
            errors.add("R2/R7 missing stage 2 and CI measurements")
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
        if len(tool_outputs[host]) != 3 or not all(SHA.fullmatch(line.split()[1]) for line in tool_outputs[host]):
            errors.add(f"{host} R1 tool outputs")
    if summary and matrices:
        print_sizes(inventories)
        if len(set(map(frozenset, tool_outputs.values()))) != 1:
            errors.add("R1 tool output identity")
        if not UPSTREAM_TOOL_HOSTS <= tool_upstream:
            errors.add("R1 tool output upstream")
        equal = {}
        for suite, expected in {**EXPECTED, "target": TRIPLES, "glibc": GLIBC}.items():
            matches = sum(all(k in m[suite] and m[suite][k] == matrices[0][suite][k] for m in matrices)
                          for k in expected)
            equal[suite] = f"{matches}/{len(expected)}"
            current = {"target": CURRENT, "glibc": CURRENT_GLIBC}.get(suite, expected)
            for key in expected:
                found = [m[suite][key] for m in matrices if key in m[suite]]
                if any(value != found[0] for value in found) or key in current and len(found) != len(matrices):
                    errors.add(f"R2 {suite} identity")
                elif len(found) != len(matrices):
                    unmet.add(f"R2 {suite} coverage")
        ubsan = {k for k in EXPECTED["ubsan"] if k[0] != MAC11}
        matched = sum(all(k in m["ubsan"] and m["ubsan"][k] == matrices[0]["ubsan"][k] for m in matrices)
                      for k in ubsan)
        for suite in ("asan", "tsan"):
            for key in sorted(EXPECTED[suite]):
                if "macos" not in key[0]:
                    continue
                by_host = {h: m[suite][key] for h, m in zip(scores, matrices) if key in m[suite]}
                if (len(by_host) == len(HOSTS) and
                        any(by_host[h] != by_host[HOSTS[0]] for h in HOSTS if h.endswith("windows"))):
                    errors.add(f"R2 {suite} {key[0]} {key[1]} differs on Windows hosts. "
                               "GetModuleFileNameW supplies a drive-qualified install path in the Mach-O rpath "
                               "(Windows/Path.inc:207-237).")
        if not CURRENT_RUNS <= executed:
            errors.add("R1 current runtime coverage")
        if executed != RUNS:
            unmet.add("R1 runtime coverage")
        if len(sanitizers) != 42:
            errors.add("R6 runtime coverage")
        total = sum(len(m["target"].keys() & TRIPLES.keys()) for m in matrices)
        print(f"R1 built {total}/{len(TRIPLES)*len(HOSTS)} pairs and ran {len(executed)}/{len(RUNS)} distinct checks. "
              f"R2 across {len(scores)}/6 reporting hosts matched {equal['target']} targets, {equal['glibc']} glibc versions, "
              f"{equal['programs']} program rows, {matched}/16 UBSan ({equal['ubsan']} including macOS 11), "
              f"{equal['asan']} ASan and {equal['tsan']} TSan rows. "
              f"R1 dlltool, lib and objcopy outputs matched upstream on {len(tool_upstream & UPSTREAM_TOOL_HOSTS)}/3 hosts with LLVM binaries. "
              f"R6 ran {len(sanitizers)}/42 supported checks. R7 reproduced updates on {updates}/6 hosts.\n")
    print("R1 includes hosted, WASI and freestanding targets. The cache probe builds x86_64-linux-musl C++ twice.\n")
    print("R4 shows median tonic / Clang seconds for -O2 -c targeting x86_64-linux-musl and the median of the paired tonic / Clang ratios over alternating trials (10 for SQLite and C++, 5 for real projects). "
          "On each host tonic’s median --version time must be no slower than upstream Clang’s. R5 uses decimal MB. "
          "The host artifacts include full hashes, flags, raw samples and baseline provenance.\n")
    for title, messages in (("Failed checks", errors), ("Unmet, not blocking the release", unmet)):
        if messages:
            print(f"{title}\n")
            for message in sorted(messages):
                print("-", message)
                print(f"{title}: {message}", file=sys.stderr)
            print()
    return bool(errors)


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
        paths = {h: d for h, d in paths.items() if (d / "sizes.json").is_file()}
    sys.exit(report(paths, args.run, not args.measure, args.live))
