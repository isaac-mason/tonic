"""Exercise the public scoreboard command with one corrupted measurement per run."""

import json
import os
import runpy
import subprocess
import sys
import tempfile
from pathlib import Path

import matrix
from report import HOSTS, TARGETS, UBSAN, measure_sizes

HERE = Path(__file__).resolve().parent
GOOD, BAD = "a" * 64, "b" * 64
COMMIT = "f" * 40
PIN = dict(line.split("=", 1) for line in (HERE.parents[1] / "pins").read_text().splitlines()
           if line.startswith("llvm_"))


def fixture(root):
    def write(name, text):
        (directory / name).write_text(text)

    tools = "cc c++ ld.lld ld64.lld lld-link wasm-ld ar ranlib objcopy rc dlltool lib"
    cache = dict(cold="", warm="", pieces=4, reused=4)
    builds = dict(targets={}, glibc={}, prebuilt=[], cache=cache, tools=dict.fromkeys(tools.split(), ""))
    runs = []
    for target, minimum in matrix.targets():
        tests = ["hello", "debug", "threads", "cxx"]
        if target == "wasm32-wasi-musl":
            tests = tests[:2]
        elif target.endswith("-freestanding"):
            tests = ["wasm"] if target.startswith("wasm") else [".c", ".cpp"]
        builds["targets"][target] = {t: {"sha256": [GOOD, GOOD] if t == "wasm" else GOOD} for t in tests}
        for test in (["hello", "threads"] if tests == ["wasm"] else tests):
            if not test.startswith("."):
                name = "hello-debug" if test == "debug" else test
                runs.append(f"{target} {name} passed\n")
        if minimum:
            for version in matrix.versions():
                if version >= minimum:
                    builds["glibc"][target + "." + ".".join(map(str, version))] = {"sha256": GOOD}
    assert (len(builds["targets"]), len(builds["glibc"]), len(runs)) == (245, 2002, 746)
    compiles = {"startup_ms": {"tonic": [10] * 31, "clang": [12] * 31}}
    for name, count in [("sqlite", 1), ("cxx", 9), ("real", 125)]:
        hashes = {str(i): dict(tonic=GOOD, clang=GOOD) for i in range(count)}
        compiles[name] = dict(hashes=hashes, times=dict(tonic=[1.0], clang=[1.0]))
    programs = []
    for target in UBSAN + ["x86_64-linux-gnu", "aarch64-linux-gnu", "aarch64-macos.11.0"]:
        for test in ["hello", "threads", "cxx", "debug"]:
            programs.append(f"{target} {test} {GOOD}\n")
        if target.endswith(("-musl", "-linux-gnu")):
            programs.append(f"{target} library {GOOD} {GOOD} {GOOD}\n")
    for arch in ["wasm32", "wasm64"]:
        programs.append(f"{arch}-freestanding wasm {GOOD} {GOOD}\n")
    assert len(programs) == 50
    for host in HOSTS:
        directory = root / ("results-" + host)
        directory.mkdir()
        write("host", host)
        write("tonic.sha256", GOOD)
        write("archive.sha256", GOOD)
        write("build.json", json.dumps(dict(id=123, head_sha=COMMIT, path=".github/workflows/stage2.yml",
                                            host=host, compiler=GOOD, archive=GOOD)))
        write("matrix.json", json.dumps(builds))
        write("runs.txt", "".join(runs))
        write("programs.txt", "".join(programs))
        for suite in ["asan", "tsan", "ubsan"]:
            rows = []
            for target in UBSAN + (["aarch64-macos.11.0"] if suite == "ubsan" else []):
                if suite == "tsan" and "windows" in target:
                    continue
                status = "rejected -" if suite == "asan" and target == "aarch64-windows-gnu" else "passed " + GOOD
                rows.extend(f"{target} {lang} {status}\n" for lang in ["c", "cxx"])
            write(suite + ".txt", "".join(rows))
        write("tsan-negative.txt", "".join(f"{t} {lang} rejected\n" for t in TARGETS
                                           if "windows" in t for lang in ["cc", "c++"]))
        write("compiles.json", json.dumps(compiles))
        write("tools.txt", f"tonic.lib {GOOD}\nlist.txt {GOOD}\ntonic2.lib {GOOD}\nobjcopy.o {GOOD}\n"
              + ("upstream equal\n" if host in ("x86_64-linux", "aarch64-linux", "aarch64-windows") else ""))
        largest = {f"lib/file-{i}": 16_000_000 - i for i in range(15)}
        write("sizes.json", json.dumps(dict(archive=55_000_000, installed=430_000_000, largest=largest)))
        write("update.log", "".join(f"ok: {c}\n" for c in "llvm glibc musl mingw linux macos zlib zstd sqlite box2d".split()))
        write("update.exit", "0")
        if host.endswith("macos"):
            label = f"Source {PIN['llvm_commit']}, clang/cmake/caches/Release.cmake, ThinLTO + PGO, build 1"
        elif host == "x86_64-windows":
            label = f"Source {PIN['llvm_commit']}, build_llvm_release.bat, Sema.cpp IR PGO, no ThinLTO, build 2"
        else:
            version = PIN["llvm_tag"].removeprefix("llvmorg-")
            binary = {
                "aarch64-windows": f"clang+llvm-{version}-aarch64-pc-windows-msvc.tar.xz",
                "aarch64-linux": f"LLVM-{version}-Linux-ARM64.tar.zst",
                "x86_64-linux": f"LLVM-{version}-Linux-X64.tar.zst",
            }
            label = f"LLVM {binary[host]} (sha256:{GOOD})"
        write("baseline.txt", label)
    jobs = []
    for job_id, host in enumerate(HOSTS):
        step = dict(name=f"Cross-compile for {host}", conclusion="success",
                    startedAt="2026-01-01T12:00:00Z", completedAt="2026-01-01T12:15:00Z")
        jobs.append(dict(name=f"build ({host}, target, runner)", databaseId=job_id, steps=[step]))
        (root / f"cores-{job_id}").write_text("12\n")
    (root / "run.json").write_text(json.dumps(dict(databaseId=123, headSha=COMMIT, workflowName="stage2",
                                                  conclusion="success",
                                                  createdAt="2026-01-01T12:00:00Z", updatedAt="2026-01-01T13:00:00Z",
                                                  jobs=jobs)))


def check(root, reason=None):
    proc = subprocess.run([HERE.parent / "bar.sh", "--summary", root, root / "run.json"],
                          capture_output=True, text=True)
    assert "| Measure |" in proc.stdout and "R1 built " in proc.stdout, proc.stderr[:1000]
    if reason is None:
        assert proc.returncode == 0, proc.stderr
        assert "`lib/file-14`" in proc.stdout and "15,999,986" in proc.stdout
        assert proc.stdout.count("Stage 2, IR PGO") == 6
        assert proc.stdout.count("Stage 2, IR PGO + ThinLTO") == 4
        assert "10.00 / 12.00" in proc.stdout
        assert "746/746" in proc.stdout and "Sema.cpp IR PGO, no ThinLTO" in proc.stdout
    elif not proc.returncode or reason not in proc.stderr:
        raise AssertionError(f"{reason} returned {proc.returncode}\n{proc.stderr[:1000]}")
    return proc.stdout


def corrupt(root, name, old, new, reason, host=HOSTS[0]):
    path = (root / ("results-" + host) if host else root) / name
    original = path.read_text()
    assert old in original, (path, old)
    try:
        path.write_text(original.replace(old, new, 1))
        check(root, reason)
    finally:
        path.write_text(original)


def compile_fixture(root, bad):
    # Run the real comparison loop, with only the compiler and corpus replaced.
    entry = runpy.run_path(str(HERE / "compile.py"))["main"]
    context = entry.__globals__
    for cxx in (True, False):
        flags = context["drivers"](root / "tonic", root / "clang", cxx)["clang"][1:]
        assert not any(f.startswith(("-f", "-D", "-W", "-no", "--gcc-toolchain")) for f in flags)

    startup = []

    def timed(command):
        if command[1:] == ["--version"]:
            startup.append(command[0].name)
            return 0.010 if command[0].name == "tonic" else 0.012
        if "-o" in command:
            data = b"bad" if bad and command[0].name == "clang" else b"good"
            command[-1].write_bytes(data)
        return 1.0

    (root / "host").write_text("aarch64-linux\n")
    context.update(timed=timed, source_files=lambda _: {c: [(root / "test.c", [])] for c in ("sqlite", "cxx", "real")})
    sys.argv = ["compile.py", str(root / "tonic"), str(root / "clang"), str(root), str(root)]
    entry()
    assert startup[:2] == ["tonic", "clang"]
    assert startup[2:] == ["tonic", "clang", "clang", "tonic"] * 15 + ["tonic", "clang"]
    assert json.loads((root / "compiles.json").read_text())["startup_ms"] == {
        "tonic": [10] * 31, "clang": [12] * 31,
    }


def identity_fixture(root):
    # Exercise both CI steps offline. Only the GitHub artifact service is fake.
    results = root / "results"
    results.mkdir()
    fixture(results)
    run_file = results / "run.json"
    run = json.loads(run_file.read_text())
    run["jobs"] = [dict(name="build (aarch64-linux, ubuntu-24.04-arm)", databaseId=1234,
                        steps=[dict(name="Cross-compile for aarch64-linux", conclusion="success",
                                    startedAt="2026-01-01T12:00:00Z", completedAt="2026-01-01T12:15:00Z")])]
    run_file.write_text(json.dumps(run))
    gh = root / "gh"
    gh.write_text(r"""#!/bin/sh
case "$1 $2" in
    "api --help") echo "--allow-escape-sequences" ;;
    "api --allow-escape-sequences")
        test "$3" = repos/fixture/actions/jobs/1234/logs || exit 2
        printf '\033[36;1mstep\033[0m\n  TONIC_JOBS: 12\n' ;;
    "api repos/fixture/actions/jobs/1234/logs")
        echo "the response contains terminal escape sequences" >&2
        exit 1 ;;
    "run view") cat results/run.json ;;
    *) exit 2 ;;
esac
""")
    gh.chmod(0o755)
    summary = root / "summary.md"
    env = dict(os.environ, PATH=f"{root}{os.pathsep}{os.environ['PATH']}", GITHUB_STEP_SUMMARY=str(summary),
               GITHUB_REPOSITORY="fixture", BUILD_RUN_ID="123")

    def step(name):
        return subprocess.run([HERE / "ci.sh", name], cwd=root, env=env, capture_output=True, text=True)

    return step("collect"), step("publish")


def separator_rule():
    compare = runpy.run_path(str(HERE / "compile.py"))["compare"]
    plain, slashed = b"obj C:\\src\\a.c\0", b"obj C:/src/a.c\0"
    assert compare(plain, plain, True) == "equal"
    assert compare(plain, slashed, True) == "separator"
    assert compare(plain, slashed, False) == "mismatch"
    assert compare(plain, slashed.replace(b"obj", b"obi"), True) == "mismatch"
    assert compare(plain, slashed + b"\0", True) == "mismatch"


def main(root):
    separator_rule()
    archive = root / "archive"
    archive.write_bytes(b"test")
    tree = root / "tree"
    (tree / "lib").mkdir(parents=True)
    for i in range(1, 17):
        (tree / "lib" / str(i)).write_bytes(b"x" * i)
    sizes = measure_sizes(archive, tree)
    assert sizes == dict(archive=4, installed=136, largest={f"lib/{i}": i for i in range(2, 17)})
    assert list(sizes["largest"]) == [f"lib/{i}" for i in range(16, 1, -1)]
    with tempfile.TemporaryDirectory() as workspace:
        case = Path(workspace)
        collect, publish = identity_fixture(case)
        assert collect.returncode == 0, collect.stderr
        assert (case / "cores-1234").read_text() == "12\n"
        assert publish.returncode == 0, publish.stderr
        assert (case / "summary.md").read_text() == publish.stdout == (case / "scoreboard.md").read_text()
    for mode in ("good", "bad"):
        proc = subprocess.run([sys.executable, "-B", __file__, mode, root], capture_output=True, text=True)
        assert proc.returncode == (mode == "bad"), proc.stderr
        assert ("R3 object comparison failed" in proc.stderr) == (mode == "bad"), proc.stderr
    fixture(root)
    check(root)
    tests = [
        ("build.json", "stage2.yml", "stage1.yml", "R4/R5 stage 2 release"),
        ("build.json", "stage2.yml", "test.yml", "R4/R5 stage 2 release"),
        ("build.json", '"id": 123', '"id": 124', "R4/R5 package source"),
        ("build.json", COMMIT, "0" * 40, "R4/R5 package source"),
        ("build.json", HOSTS[0], HOSTS[1], "R4/R5 package host"),
        ("build.json", '"compiler": "' + GOOD, '"compiler": "' + BAD, "R4/R5 compiler"),
        ("build.json", '"archive": "' + GOOD, '"archive": "' + BAD, "R4/R5 archive"),
        ("archive.sha256", GOOD, "bad", "R4/R5 archive"),
        ("run.json", "stage2", "stage1", "R4/R5 package source", None),
        ("compiles.json", '"clang": "' + GOOD, '"clang": "' + BAD, "R3 sqlite"),
        ("compiles.json", '"0": {', '"0": {"mismatch": true,', "R3 sqlite"),
        ("matrix.json", GOOD, BAD, "R2 target"),
        ("matrix.json", '"glibc": {', '"glibc": {"unknown": {},', "R1 glibc"),
        ("matrix.json", '"sha256":', '"missing":', "R1 targets"),
        ("matrix.json", '"ar": ""', '"ar": "error"', "R1 tools"),
        ("matrix.json", '"prebuilt": []', '"prebuilt": ["crt.o"]', "R1 prebuilt"),
        ("matrix.json", '"reused": 4', '"reused": 3', "R1 cache"),
        ("matrix.json", '"cold": ""', '"cold": "error"', "R1 cache"),
        ("matrix.json", '"warm": ""', '"warm": "error"', "R1 cache"),
        ("runs.txt", "passed", "failed", "R1 execution"),
        ("programs.txt", GOOD, BAD, "R2 programs"),
        ("programs.txt", "hello", "unknown", "R2 programs"),
        ("ubsan.txt", GOOD, BAD, "R2 ubsan"),
        ("asan.txt", GOOD, BAD, "R2 asan"),
        ("tsan.txt", GOOD, BAD, "R2 tsan"),
        ("asan.txt", GOOD, BAD, "GetModuleFileNameW", "x86_64-windows"),
        ("tsan.txt", GOOD, BAD, "GetModuleFileNameW", "aarch64-windows"),
        ("compiles.json", '"cxx": {"hashes": {', '"cxx": {"hashes": {"extra": {"tonic": "x", "clang": "x"},', "R3 cxx"),
        ("compiles.json", '"124": {', '"124": {"mismatch": true,', "R3 real"),
        ("matrix.json", '"glibc": {"aarch64-linux-gnu.2.17.0": {"sha256": "' + GOOD,
         '"glibc": {"aarch64-linux-gnu.2.17.0": {"sha256": "' + BAD, "R2 glibc"),
        ("runs.txt", "hello passed", "hello passed extra", "R1 execution"),
        ("programs.txt", "hello ", "missing ", "R1 release targets"),
        ("programs.txt", GOOD, "bad", "R2 programs"),
        ("host", HOSTS[0], "unknown", "wrong host"),
        ("baseline.txt", "ThinLTO + PGO", "Release", "R3/R4 baseline"),
        ("baseline.txt", "Linux-ARM64", "Linux-X64", "R3/R4 baseline", "aarch64-linux"),
        ("sizes.json", "55000000", "58000001", "R5 archive", "x86_64-linux"),
        ("sizes.json", "55000000", "102000001", "R5 archive", "x86_64-windows"),
        ("compiles.json", '"tonic": [1.0]', '"tonic": [1.031]', "R4 sqlite"),
        ("compiles.json", '"clang": [1.0]', '"clang": [0.0]', "R4 sqlite"),
        ("compiles.json", json.dumps([10] * 31), json.dumps([12.001] * 31), "R4 startup"),
        ("compiles.json", json.dumps([12] * 31), json.dumps([9] * 31), "R4 startup"),
        ("compiles.json", json.dumps([10] * 31), json.dumps([10] * 30), "R4 tonic startup samples"),
        ("compiles.json", json.dumps([12] * 31), json.dumps([12] * 30 + [0]), "R4 clang startup samples"),
        ("compiles.json", json.dumps([12] * 31), "[]", "R4 clang startup samples"),
        ("sizes.json", "55000000", "55000001", "R5 archive"),
        ("sizes.json", "430000000", "430000001", "R5 installed"),
        ("sizes.json", '"lib/file-0": 16000000, ', '', "R5 largest files"),
        ("sizes.json", '"lib/file-0": 16000000', '"lib/file-0": -1', "R5 largest files"),
        ("asan.txt", "passed", "failed", "R6 asan"),
        ("tsan.txt", "passed", "failed", "R6 tsan"),
        ("ubsan.txt", "passed", "failed", "R6 ubsan"),
        ("asan.txt", "rejected", "accepted", "R6 ASan rejection"),
        ("tsan-negative.txt", "rejected", "accepted", "R6 TSan rejection"),
        ("update.log", "ok: llvm", "ok: unrelated", "R7 components"),
        ("update.exit", "0", "1", "R7 update"),
        ("run.json", "success", "failure", "R7 CI", None),
        ("run.json", "13:00:00", "13:00:01", "R7 CI", None),
        ("baseline.txt", "Sema.cpp", "untrained", "R3/R4 baseline", "x86_64-windows"),
    ]
    for key in ["cxx", "real"]:
        original = json.loads((root / ("results-" + HOSTS[0]) / "compiles.json").read_text())[key]
        slow = dict(original, times=dict(tonic=[1.04], clang=[1.0]))
        tests.append(("compiles.json", json.dumps(original), json.dumps(slow), f"R4 {key}"))
        slow_pairs = dict(original, times=dict(tonic=[1.04, 1.05, 1.0], clang=[1.0, 1.0, 1.0]))
        tests.append(("compiles.json", json.dumps(original), json.dumps(slow_pairs), f"R4 {key}"))
    equal_pair = '"0": {"tonic": "' + GOOD + '", "clang": "' + GOOD + '"'
    separator_pair = '"0": {"tonic": "' + GOOD + '", "clang": "' + BAD + '", "separator": true'
    tests += [
        ("compiles.json", equal_pair, separator_pair, "R3 sqlite separator rule off Windows"),
        ("compiles.json", equal_pair, separator_pair, "R3 sqlite separator rule off Windows", "aarch64-linux"),
        ("compiles.json", equal_pair, equal_pair + ', "separator": true', "R3 sqlite objects", "x86_64-windows"),
        ("tools.txt", f"tonic.lib {GOOD}", f"tonic.lib {BAD}", "R1 tool output identity"),
        ("tools.txt", "upstream equal\n", "", "R1 tool output upstream", "x86_64-linux"),
        ("tools.txt", "upstream equal\n", "", "R1 tool output upstream", "aarch64-windows"),
        ("tools.txt", f"tonic2.lib {GOOD}", "tonic2.lib x", "R1 tool outputs"),
        ("tools.txt", f"tonic2.lib {GOOD}\n", "", "R1 tool outputs"),
        ("tools.txt", f"objcopy.o {GOOD}", f"objcopy.o {BAD}", "R1 tool output identity", "aarch64-windows"),
    ]
    for case in tests:
        corrupt(root, *case)
    windows = root / "results-x86_64-windows" / "compiles.json"
    original = windows.read_text()
    try:
        windows.write_text(original.replace(equal_pair, separator_pair, 1))
        assert "1/1 (1 by separator rule)" in check(root)
    finally:
        windows.write_text(original)
    samples = root / ("results-" + HOSTS[0]) / "compiles.json"
    original = samples.read_text()
    try:
        data = json.loads(original)
        # Equality passes even on a host where both medians exceed 20 ms.
        data["startup_ms"] = {"tonic": [32] * 16 + [33] * 15, "clang": [32] * 31}
        samples.write_text(json.dumps(data))
        assert "32.00 / 32.00" in check(root)
    finally:
        samples.write_text(original)
    source = root / ("results-" + HOSTS[0]) / "build.json"
    manifest = source.read_text()
    try:
        source.write_text(manifest.replace("stage2.yml", "stage1.yml"))
        assert "Stage 1 workflow (diagnostic)" in check(root, "R4/R5 stage 2 release")
        source.unlink()
        assert "Unverified" in check(root, "R4/R5 stage 2 release")
    finally:
        source.write_text(manifest)
    for name, reason in [("runs.txt", "R1 runtime coverage"), ("tsan.txt", "R6 runtime coverage")]:
        for host in HOSTS:
            path = root / ("results-" + host) / name
            path.write_text(path.read_text().replace("passed", "built", 1))
        check(root, reason)
        for host in HOSTS:
            path = root / ("results-" + host) / name
            path.write_text(path.read_text().replace("built", "passed", 1))
    check(root)
    run_file = root / "run.json"
    saved_run = run_file.read_text()
    run = json.loads(saved_run)
    run["jobs"][0]["steps"][0]["completedAt"] = "2026-01-01T12:31:00Z"
    run_file.write_text(json.dumps(run))
    check(root, "R7 stage 2")
    run_file.write_text(saved_run)
    corrupt(root, "cores-0", "12", "", "R7 missing compile job count", None)
    tools = root / ("results-" + HOSTS[0]) / "tools.txt"
    saved_tools = tools.read_text()
    tools.unlink()
    check(root, "R1 tool outputs")
    tools.write_text(saved_tools)
    (root / ("results-" + HOSTS[0]) / "sizes.json").unlink()
    check(root, "missing scoreboard")
    print(f"Passed the separator rule, the complete scoreboard and {len(tests)+10} corrupted fixtures")


if __name__ == "__main__":
    if len(sys.argv) > 1:
        compile_fixture(Path(sys.argv[2]), sys.argv[1] == "bad")
    else:
        with tempfile.TemporaryDirectory() as workspace:
            main(Path(workspace))
