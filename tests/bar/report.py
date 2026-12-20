import argparse
import json
import re
import sys
from datetime import datetime
from pathlib import Path
from statistics import median

HOSTS = ["aarch64-macos", "x86_64-macos", "aarch64-linux", "x86_64-linux", "aarch64-windows", "x86_64-windows"]
TARGETS = [h + {"macos": "", "linux": "-musl", "windows": "-gnu"}[h.split("-")[1]] for h in HOSTS]
UBSAN = TARGETS + ["x86_64-linux-gnu.2.28", "aarch64-linux-gnu.2.38"]
PROGRAMS = ["hello", "threads", "cxx", "debug"]
SHA = re.compile("[0-9a-f]{64}")


def digest_rows(directory, suite):
    rows = {}
    for line in (directory / (suite + ".txt")).read_text().splitlines():
        cols = line.split()
        if len(cols) < 3:
            continue
        target, name = cols[:2]
        values = cols[2:] if suite == "programs" else cols[3:]
        if len(values) != {"library": 3, "wasm": 2}.get(name, 1) or not all(map(SHA.fullmatch, values)):
            continue
        key = (target, name)
        if key in rows:
            raise ValueError(f"duplicate {key} in {suite}")
        rows[key] = values
    return rows


def matching(rows, expected):
    return sum(all(key in row and row[key] == rows[0][key] for row in rows) for key in expected)


def passed(directory, suite, status="passed"):
    result = set()
    for line in (directory / (suite + ".txt")).read_text().splitlines():
        cols = line.split()
        if len(cols) >= 3 and cols[2] == status:
            result.add(tuple(cols[:2]))
    return result


def runtime_count(targets):
    total = 0
    for target in targets:
        if target in ("wasm32-wasi-musl", "wasm32-freestanding", "wasm64-freestanding"):
            total += 2
        elif not target.endswith("-freestanding"):
            total += 4
    return total


def host_scores(directory):
    compiles = json.loads((directory / "compiles.json").read_text())
    counts = []
    times = []
    for corpus in ("sqlite", "cxx", "real"):
        hashes = compiles[corpus]["hashes"]
        equal = sum(p["tonic"] == p["clang"] and "mismatch" not in p for p in hashes.values())
        counts.append(f"{equal}/{len(hashes)}")
        samples = compiles[corpus]["times"]
        t, c = (median(samples[k]) for k in ("tonic", "clang"))
        times.append(f"{t:.2f}/{c:.2f} ({100*(t/c-1):+.1f}%)")

    programs = digest_rows(directory, "programs")
    pairs = sum(all((target, p) in programs for p in PROGRAMS) for target in TARGETS)
    runs = passed(directory, "runs")
    rejected = passed(directory, "asan", "rejected") | passed(directory, "tsan-negative", "rejected")
    support = {}
    native = {}
    for suite, targets in [
        ("asan", [t for t in UBSAN if t != "aarch64-windows-gnu"]),
        ("tsan", [t for t in UBSAN if "windows" not in t]),
        ("ubsan", UBSAN),
    ]:
        expected = {(t, p) for t in targets for p in ("c", "cxx")}
        native[suite] = passed(directory, suite) & expected
        support[suite] = len(native[suite] | (passed(directory, suite, "built") & expected))

    sizes = json.loads((directory / "sizes.json").read_text())
    update = (directory / "update.log").read_text(errors="replace")
    components = len(set(re.findall(r"^ok: (\w+)", update, re.M)))
    updated = components == 10 and int((directory / "update.exit").read_text()) == 0
    matrix = json.loads((directory / "matrix.json").read_text())
    values = matrix["targets"]
    built = {name for name, tests in values.items() if tests and all("sha256" in t for t in tests.values())}
    glibc = sum("sha256" in t for t in matrix["glibc"].values())
    tools = sum(not error for error in matrix["tools"].values())
    cache = matrix["cache"]
    rows = {
        "R1 targets built": f"{len(built)}/{len(values)}",
        "R1 glibc versions linked": f"{glibc}/{len(matrix['glibc'])}",
        "R1 tools exercised": f"{tools}/{len(matrix['tools'])}",
        "R1 shipped / generated / reused pieces": f"{len(matrix['prebuilt'])} / {cache['pieces']} / {cache['reused']}",
        "R1 release host targets built": f"{pairs}/6",
        "R1 outputs executed successfully": f"{len(runs)}/{runtime_count(values)}",
        "R2 tonic SHA-256 prefix": (directory / "tonic.sha256").read_text().strip()[:12],
        "R2 program rows built": f"{len(programs)}/50",
        "R2 UBSan rows built (incl. macOS 11)": f"{len(digest_rows(directory, 'ubsan'))}/18",
        "R3 equal objects, SQLite / C++ / real": " · ".join(counts),
        "R4 SQLite (s)": times[0],
        "R4 C++ tools (s)": times[1],
        "R4 real (s)": times[2],
        "R4 tonic --version (ms)": f"{compiles['version_ms']:.2f}",
        "R5 archive / installed (MB)": f"{sizes['archive']/1e6:.2f} / {sizes['installed']/1e6:.2f}",
        "R6 ASan / TSan / UBSan built without failures":
            f"{support['asan']}/14 · {support['tsan']}/12 · {support['ubsan']}/16",
        "R6 unsupported pairs rejected": f"{len(rejected)}/6",
        "R7 update checks": f"{components}/10, exit {(directory/'update.exit').read_text().strip()}",
    }
    return rows, runs, native, updated, built, values


def minutes(start, end):
    def parse(s):
        return datetime.fromisoformat(s.replace("Z", "+00:00"))
    return (parse(end) - parse(start)).total_seconds() / 60


def build_scores(run_file, directories, scores):
    run = json.loads(run_file.read_text())
    builds = {host: {} for host in HOSTS}
    durations = []
    for job in run["jobs"]:
        for step in job["steps"]:
            if not step["name"].startswith("Cross-compile for ") or step["conclusion"] != "success":
                continue
            builder = job["name"].split("(")[1].split(",")[0]
            target = step["name"].split()[-1]
            if target not in directories:
                continue
            builds[target][builder] = (directories[target] / "tonic.sha256").read_text().strip()
            duration = minutes(step["startedAt"], step["completedAt"])
            cores = (run_file.parent / f"cores-{job['databaseId']}").read_text().strip()
            durations.append(f"{builder} → {target} {duration:.1f} min ({cores} cores)")
    extra = run_file.with_name("stage2.txt")
    if extra.exists():
        for line in extra.read_text().splitlines():
            if not line.strip():
                continue
            commit, builder, target, digest, *timing = line.split()
            if (commit != run["headSha"] or not SHA.fullmatch(digest) or builder not in HOSTS
                    or target not in HOSTS or len(timing) not in (0, 2)):
                raise ValueError(f"invalid stage 2 result {line}")
            if builder in builds[target]:
                raise ValueError(f"duplicate stage 2 build {builder} → {target}")
            builds[target][builder] = digest
            if timing:
                seconds, jobs = map(int, timing)
                if seconds < 0 or jobs < 1:
                    raise ValueError(f"invalid stage 2 timing {line}")
                durations.append(f"{builder} → {target} {seconds/60:.1f} min ({jobs} jobs)")
    for host in directories:
        hashes = builds[host]
        scores[host]["R2 stage 2 distinct hashes and builders"] = f"{len(set(hashes.values()))} from {len(hashes)}/6"
    duration = minutes(run["createdAt"], run["updatedAt"])
    print(f"Build {run['databaseId']} at {run['headSha'][:12]} took {duration:.1f} min "
          f"({run['conclusion'] or 'running'}).\n")
    if durations:
        print("R7 stage 2 times for uninterrupted builds were " + ", ".join(durations) + ".\n")
    print("R2 counts only stage 2 binaries. The other CI binaries are native bootstrap builds. "
          "Stage 1 workflow timings include tar creation.\n")


def report(directories, run_file):
    scores = {}
    executed, sanitizers = set(), set()
    updates = total = 0
    matrices = []
    for host, directory in directories.items():
        if (directory / "host").read_text().strip() != host:
            raise ValueError(f"wrong host in {directory}")
        scores[host], runs, native, updated, built, values = host_scores(directory)
        executed |= runs
        for suite, rows in native.items():
            sanitizers.update((suite, *key) for key in rows)
        updates += updated
        total += len(built)
        matrices.append(values)
    print("## tonic scoreboard\n")
    if run_file:
        build_scores(run_file, directories, scores)
    for host, directory in directories.items():
        label = (directory / "baseline.txt").read_text().strip()
        scores[host]["R3/R4 upstream"] = ("Source, Release.cmake, ThinLTO + PGO" if label.startswith("Source ")
                                         else "LLVM binary" if label.startswith("LLVM ") else label)
    print("| Measure |", " | ".join(scores), "|")
    print("|---|" + "---:|" * len(scores))
    for row in next(iter(scores.values())):
        print("|", row, "|", " | ".join(host[row] for host in scores.values()), "|")
    print()
    if len(scores) > 1:
        programs = [(t, p) for t in UBSAN + ["aarch64-macos.11.0", "x86_64-linux-gnu", "aarch64-linux-gnu"]
                    for p in PROGRAMS]
        programs += [(t, "library") for t in ["x86_64-linux-musl", "aarch64-linux-musl", "x86_64-linux-gnu", "aarch64-linux-gnu"]]
        programs += [(t, "wasm") for t in ["wasm32-freestanding", "wasm64-freestanding"]]
        ubsan = [(t, p) for t in UBSAN for p in ("c", "cxx")]
        extra = [("aarch64-macos.11.0", p) for p in ("c", "cxx")]
        p_rows = [digest_rows(d, "programs") for d in directories.values()]
        u_rows = [digest_rows(d, "ubsan") for d in directories.values()]
        targets = set(matrices[0])
        if any(set(m) != targets for m in matrices):
            raise ValueError("target lists differ across hosts")
        identical = sum(all("sha256" in test for test in matrices[0][t].values()) and
                        all(m[t] == matrices[0][t] for m in matrices) for t in targets)
        print(f"R1 built {total}/{len(targets)*len(HOSTS)} pairs, with {identical}/{len(targets)} targets "
              f"identical across the reporting hosts and {len(executed)}/{runtime_count(targets)} distinct runtime checks passed. "
              f"R2 matched {matching(p_rows, programs)}/50 program rows and {matching(u_rows, ubsan)}/16 UBSan rows "
              f"across {len(scores)}/6 hosts, plus {matching(u_rows, extra)}/2 macOS 11 checks. "
              f"R6 ran {len(sanitizers)}/42 supported checks. R7 reproduced updates on {updates}/6 hosts.\n")
    print("R1 includes the libc triples, WASI, and freestanding C/C++ object checks (linked programs for WebAssembly). "
          "The cache probe builds x86_64-linux-musl C++ twice using a fresh global cache.\n")
    print("R4 shows median tonic / Clang seconds and relative difference for -O2 -c targeting x86_64-linux-musl. "
          "R5 uses decimal MB. Full hashes, flags, raw samples and baseline provenance are in the host artifacts.\n")
    print("R7 reports the exit code of ./update --check. After an early exit, "
          "the component count includes individual checks for any missing results.\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("run", type=Path, nargs="?")
    parser.add_argument("--measure", nargs=2, type=Path)
    args = parser.parse_args()
    if args.measure:
        archive, tree = args.measure
        sizes = {"archive": archive.stat().st_size,
                 "installed": sum(f.stat().st_size for f in tree.rglob("*") if f.is_file() and not f.is_symlink())}
        (args.directory / "sizes.json").write_text(json.dumps(sizes))
        report({(args.directory / "host").read_text().strip(): args.directory}, None)
    else:
        paths = {h: args.directory / ("results-" + h) for h in HOSTS}
        present = {h: d for h, d in paths.items() if (d / "sizes.json").is_file()}
        if present:
            report(present, args.run)
        if present != paths:
            sys.exit("missing scoreboard results for " + ", ".join(sorted(set(paths) - set(present))))
