"""Exercise the public scoreboard command with one corrupted measurement per run."""

import copy
import json
import os
import runpy
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timedelta, timezone
from pathlib import Path

import matrix
from report import BUILDERS, EXPECTED, HOSTS, REJECTIONS, SANITIZERS, TARGETS, UBSAN, measure_sizes

HERE = Path(__file__).resolve().parent
GOOD, BAD = "a" * 64, "b" * 64
COMMIT = "f" * 40
PIN = dict(line.split("=", 1) for line in (HERE.parents[1] / "pins").read_text().splitlines()
           if line.startswith("llvm_"))


def fixture(root):
    def write(name, text):
        (directory / name).write_text(text)

    tools = "cc c++ ld.lld ld64.lld lld-link wasm-ld ar ranlib objcopy rc dlltool lib clang-scan-deps"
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
    for target in UBSAN + ["x86_64-macos.11.0", "aarch64-macos.11.0"]:
        for test in ["hello", "threads", "cxx", "debug"]:
            programs.append(f"{target} {test} {GOOD}\n")
        if target.endswith(("-musl", "-linux-gnu")):
            programs.append(f"{target} library {GOOD} {GOOD} {GOOD}\n")
        if target.endswith(("-macos", "-windows-gnu")):
            programs.append(f"{target} shared {GOOD} {GOOD}\n")
    for arch in ["wasm32", "wasm64"]:
        programs.append(f"{arch}-freestanding wasm {GOOD} {GOOD}\n")
    assert len(programs) == 58
    for host in HOSTS:
        directory = root / ("results-" + host)
        directory.mkdir()
        write("host", host)
        write("tonic.sha256", GOOD)
        write("archive.sha256", GOOD)
        write("build.json", json.dumps(dict(id=123, head_sha=COMMIT, path=".github/workflows/stage2.yml",
                                            attempt=1, host=host, builder=BUILDERS[host],
                                            compiler=GOOD, archive=GOOD)))
        write("matrix.json", json.dumps(builds))
        write("runs.txt", "".join(runs))
        write("programs.txt", "".join(programs))
        for suite in ["asan", "tsan", "ubsan"]:
            rows = [f"{target} {test} passed {GOOD}\n" for target, test in sorted(EXPECTED[suite])]
            rows += [f"{target} {test} rejected -\n" for target, test in sorted(REJECTIONS.get(suite, ()))]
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
        write("update.json", json.dumps(dict(run="123", attempt="1", sha=COMMIT, host=host, compiler=GOOD)))
        write("features.json", json.dumps(dict(attempt="1", compiler=GOOD)))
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
    history = [dict(name=f"{host} / {step}", started_at="2026-01-01T12:00:00Z", conclusion="success")
               for host in HOSTS for step in ("build (a, b, c)", "package", "test", "features")]
    for job_id, host in enumerate(HOSTS):
        builder = BUILDERS[host]
        step = dict(name=f"Cross-compile for {host}", conclusion="success",
                    startedAt="2026-01-01T12:00:00Z", completedAt="2026-01-01T12:15:00Z")
        runner = "macos-15" if host.endswith("-macos") else "runner"
        jobs.append(dict(name=f"{host} / build ({builder}, {host}, {runner})", status="completed",
                         conclusion="success", databaseId=job_id, steps=[step]))
        (root / f"cores-{job_id}").write_text("12\n")
    (root / "run.json").write_text(json.dumps(dict(databaseId=123, headSha=COMMIT, workflowName="stage2",
                                                  attempt=1, conclusion="success",
                                                  createdAt="2026-01-01T12:00:00Z", updatedAt="2026-01-01T13:00:00Z",
                                                  jobs=jobs, attempts=[history])))


INFORM = "Not required for the release: "


def check(root, reason=None, live=False, env=None, unmet=None):
    command = [HERE.parent / "bar.sh", "--summary"]
    if live:
        command.append("--live")
    command += [root, root / "run.json"]
    context = dict(os.environ, GITHUB_RUN_ID="123", GITHUB_RUN_ATTEMPT="1", GITHUB_SHA=COMMIT)
    if env:
        context.update(env)
    proc = subprocess.run(command, capture_output=True, text=True, env=context)
    assert "| Measure |" in proc.stdout and "R1 built " in proc.stdout, proc.stderr[:1000]
    if unmet:
        assert proc.returncode == 0 and "Failed checks" not in proc.stdout + proc.stderr, proc.stderr
        assert any(line.startswith(INFORM) and unmet in line for line in proc.stderr.splitlines()), proc.stderr
        assert unmet in proc.stdout.partition("Not required for the release\n")[2], proc.stdout
    elif reason is None:
        assert proc.returncode == 0 and not proc.stderr, proc.stderr
        assert "`lib/file-14`" in proc.stdout and "15,999,986" in proc.stdout
        assert proc.stdout.count("Stage 2, IR PGO") == 6
        assert proc.stdout.count("Stage 2, IR PGO + ThinLTO") == 4
        assert "10.00 / 12.00" in proc.stdout
        assert "746/746" in proc.stdout and "Sema.cpp IR PGO, no ThinLTO" in proc.stdout
        assert "aarch64-macos → x86_64-macos" in proc.stdout
    elif not proc.returncode or not any(line.startswith("Failed checks: ") and reason in line
                                        for line in proc.stderr.splitlines()):
        raise AssertionError(f"{reason} returned {proc.returncode}\n{proc.stderr[:1000]}")
    return proc.stdout


def corrupt(root, name, old, new, reason, host=HOSTS[0], unmet=False):
    path = (root / ("results-" + host) if host else root) / name
    original = path.read_text()
    assert old in original, (path, old)
    try:
        path.write_text(original.replace(old, new, 1))
        check(root, **{"unmet" if unmet else "reason": reason})
    finally:
        path.write_text(original)


def excluded_fixture(root, matrix_file, runs_file):
    saved = matrix_file.read_text(), runs_file.read_text()
    ten = {*TARGETS, "x86_64-linux-gnu", "aarch64-linux-gnu", "wasm32-freestanding", "wasm64-freestanding"}
    try:
        data = json.loads(saved[0])
        data["targets"] = {name: tests for name, tests in data["targets"].items() if name in ten}
        data["glibc"] = {name: test for name, test in data["glibc"].items() if name.split(".")[0] in ten}
        matrix_file.write_text(json.dumps(data))
        runs_file.write_text("".join(row for row in saved[1].splitlines(True) if row.split()[0] in ten))
        output = check(root, unmet="R1 other targets (235 of 235 did not pass or were not measured)")
        assert "R1 other execution (710 of 710 did not pass or were not measured)" in output
        assert output.partition("Not required for the release\n")[2].count("\n- ") == 5, output
        del data["targets"]["x86_64-linux-gnu"]
        matrix_file.write_text(json.dumps(data))
        check(root, "R1 current targets (1 of 10 did not pass or were not measured)")
    finally:
        matrix_file.write_text(saved[0])
        runs_file.write_text(saved[1])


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
    mac_builders = {job["name"].split("(")[1].split(",")[1].strip(): job["name"].split("(")[1].split(",")[0].strip()
                    for job in run["jobs"] if "-macos," in job["name"]}
    assert mac_builders == {"aarch64-macos": "aarch64-macos", "x86_64-macos": "aarch64-macos"}
    gh = root / "gh"
    gh.write_text(r"""#!/bin/sh
case "$1 $2" in
    "api --help") echo "--allow-escape-sequences" ;;
    "api --allow-escape-sequences")
        case "$3" in
            repos/fixture/actions/jobs/*/logs) ;;
            *) exit 2 ;;
        esac
        printf '\033[36;1mstep\033[0m\n  TONIC_JOBS: 12\n' ;;
    "api repos/fixture/actions/jobs/"*)
        echo "the response contains terminal escape sequences" >&2
        exit 1 ;;
    "run view") jq 'del(.attempts)' results/run.json ;;
    "api --paginate")
        [ "$3 $4" = "repos/fixture/actions/runs/123/attempts/1/jobs?per_page=100 --jq" ] || exit 2
        jq '{jobs: .attempts[0]}' results/run.json | jq "$5" ;;
    *) exit 2 ;;
esac
""")
    gh.chmod(0o755)
    summary = root / "summary.md"
    env = dict(os.environ, PATH=f"{root}{os.pathsep}{os.environ['PATH']}", GITHUB_STEP_SUMMARY=str(summary),
               GITHUB_REPOSITORY="fixture", BUILD_RUN_ID="123", GITHUB_RUN_ID="123",
               GITHUB_RUN_ATTEMPT="1", GITHUB_SHA=COMMIT)

    def step(name):
        return subprocess.run([HERE / "ci.sh", name], cwd=root, env=env, capture_output=True, text=True)

    return step("collect"), step("publish")


def attempts_fixture(root):
    # The jobs of stage 2 run 51127370940, where only aarch64-linux was built again.
    history = json.loads((HERE / "attempts.json").read_text())
    for jobs in history:
        jobs += [dict(job, name=job["name"].replace("/ test", "/ features")) for job in jobs if job["name"].endswith("/ test")]
    run_file = root / "run.json"
    files = [run_file, *(root / f"results-{host}" / name for host in HOSTS for name in ("build.json", "update.json", "features.json"))]
    saved = {path: path.read_text() for path in files}

    def set_attempt(host, name, attempt):
        path = root / f"results-{host}" / name
        path.write_text(json.dumps(dict(json.loads(saved[path]), attempt=attempt)))

    def write(attempts, moved=()):
        run_file.write_text(json.dumps(dict(json.loads(saved[run_file]), attempt=len(attempts), attempts=attempts)))
        for host in HOSTS:
            newest = 2 if host == "aarch64-linux" else 1
            set_attempt(host, "build.json", newest)
            set_attempt(host, "update.json", str(newest))
            set_attempt(host, "features.json", str(newest))
        for host, name, attempt in moved:
            set_attempt(host, name, attempt)

    def again(step, conclusion="success", host="x86_64-linux"):
        last = copy.deepcopy(history[-1])
        for job in last:
            if job["name"].startswith(f"{host} / {step}"):
                job.update(started_at="2026-12-23T01:00:00Z", conclusion=conclusion)
        return [*history, last]

    try:
        write(history)
        output = check(root)
        assert "| Attempt of the build / package / tests / features | 1 / 1 / 1 / 1 | 1 / 1 / 1 / 1 | 2 / 2 / 2 / 2 | 1 / 1 / 1 / 1 |" in output, output
        assert "- aarch64-linux / build: failure in attempt 1, success in attempt 2\n" in output, output
        assert "- compare: failure in attempt 1, failure in attempt 2\n" in output and "- x86_64-linux" not in output, output
        write(again("test"), [("x86_64-linux", "update.json", "3")])
        assert "| 1 / 1 / 3 / 1 |" in check(root)
        failed = again("test", "failure")
        passed = copy.deepcopy(failed[-1])
        for job in passed:
            if job["name"] == "x86_64-linux / test":
                job.update(started_at="2026-12-23T02:00:00Z", conclusion="success")
        write([*failed, passed], [("x86_64-linux", "update.json", "4")])
        output = check(root)
        assert "- x86_64-linux / test: success in attempt 1, failure in attempt 3, success in attempt 4\n" in output, output
        for attempts, moved, reason in (
                (history, [("aarch64-linux", "build.json", 1)], "the package is of attempt 1, and the newest is of attempt 2"),
                (history, [("aarch64-linux", "update.json", "1")], "the results are of attempt 1, and the newest tests are of attempt 2"),
                (again("test"), [], "the results are of attempt 1, and the newest tests are of attempt 3"),
                (again("test", "failure"), [], "the newest test job, of attempt 3, is 'failure'"),
                (history, [("aarch64-linux", "features.json", "1")],
                 "the results are of attempt 1, and the newest features are of attempt 2"),
                (again("features", "failure"), [], "the newest features job, of attempt 3, is 'failure'"),
                (again("build"), [], "the package of attempt 1 is older than the build of attempt 3"),
                (again("build", "cancelled"), [], "the newest build job, of attempt 3, is 'cancelled'"),
                (again("package"), [("x86_64-linux", "build.json", 3)],
                 "the tests of attempt 1 are older than the package of attempt 3")):
            write(attempts, moved)
            check(root, f"R4/R5 package attempt ({reason}")
    finally:
        for path, text in saved.items():
            path.write_text(text)


def separator_rule():
    compare = runpy.run_path(str(HERE / "compile.py"))["compare"]
    plain, slashed = b"obj C:\\src\\a.c\0", b"obj C:/src/a.c\0"
    assert compare(plain, plain, True) == "equal"
    assert compare(plain, slashed, True) == "separator"
    assert compare(plain, slashed, False) == "mismatch"
    assert compare(plain, slashed.replace(b"obj", b"obi"), True) == "mismatch"
    assert compare(plain, slashed + b"\0", True) == "mismatch"



def suite_rows_fixture(root):
    stubs = root / "bin"
    stubs.mkdir()
    for name, text in {
        "uname": 'case $1 in -s) echo Linux ;; -m) echo none ;; esac',
        "tonic": """output= target= previous= link=1 trace= runtime= exports= list=
for argument in "$@"; do
    case $previous in -o) output=$argument ;; -target) target=$argument ;; esac
    case $argument in
    -c) link= ;;
    -\\#\\#\\#) trace=1 ;;
    -rdynamic) exports='own_function __sanitizer_print_stack_trace' ;;
    -fsanitize=address) runtime=asan list=-fsanitize-system-ignorelist=share/asan_ignorelist.txt ;;
    -fsanitize=thread) runtime=tsan/rtl ;;
    -fsanitize=undefined*) runtime=ubsan ;;
    esac
    previous=$argument
done
if [ -n "$trace" ]; then echo "$* $list" >&2; exit 0; fi
if [ -n "$link" ] && [ "$target" = aarch64-windows-gnu ]; then
    case "$*" in *-fsanitize=address*) echo "AddressSanitizer is not supported for $target"; exit 1 ;; esac
fi
printf '%s\\n' "$*" "llvm-project/compiler-rt/lib/$runtime" $exports > "$output"
if [ -n "${TONIC_GLOBAL_CACHE_DIR:-}" ]; then
    mkdir -p "$TONIC_GLOBAL_CACHE_DIR/o/piece"
    for runtime in asan_dynamic-x86_64.dll asan_osx_dynamic.dylib tsan_osx_dynamic.dylib; do
        echo runtime > "$TONIC_GLOBAL_CACHE_DIR/o/piece/libclang_rt.$runtime"
    done
    if [ -n "${TONIC_CACHE_TRACE:-}" ]; then echo "0 build $TONIC_GLOBAL_CACHE_DIR/o/piece 0" >&2; fi
fi""",
    }.items():
        (stubs / name).write_text("#!/bin/sh\n" + text + "\n")
        (stubs / name).chmod(0o755)
    env = dict(os.environ, PATH=f"{stubs}{os.pathsep}{os.environ['PATH']}", TONIC_DOCKER="0")
    for name in ("TONIC_GLOBAL_CACHE_DIR", "TONIC_ASAN_TARGETS", "TONIC_TSAN_TARGETS", "TONIC_UBSAN_TARGETS"):
        env.pop(name, None)
    for suite in SANITIZERS:
        proc = subprocess.run([HERE.parent / (suite + ".sh"), stubs / "tonic", root / suite],
                              env=env, capture_output=True, text=True)
        lines = [line.split() for line in proc.stdout.splitlines()]
        assert all(len(line) == 4 for line in lines), proc.stdout + proc.stderr
        rows = {(target, name): status for target, name, status, _ in lines}
        assert {key for key, status in rows.items() if status == "built"} == EXPECTED[suite], proc.stdout + proc.stderr
        assert {key for key, status in rows.items() if status != "built"} == REJECTIONS.get(suite, set()), proc.stdout


def early_update_fixture(root):
    repo = root / "repo"
    (repo / "tests/bar").mkdir(parents=True)
    (repo / "tests/real").mkdir(parents=True)
    (repo / "bin").mkdir()
    shutil.copy2(HERE.parent / "bar.sh", repo / "tests/bar.sh")
    shutil.copy2(HERE / "update.py", repo / "tests/bar/update.py")
    shutil.copy2(HERE / "update.sh", repo / "tests/bar/update.sh")
    shutil.copy2(HERE.parent / "host.sh", repo / "tests/host.sh")
    shutil.copy2(HERE.parents[1] / "pins", repo / "pins")
    (repo / "tests/bar/targets.txt").write_text("")

    def script(path, text):
        path.write_text(text)
        path.chmod(0o755)

    for name in ["programs.sh", "asan.sh", "tsan.sh", "ubsan.sh", "tools.sh", "real/run.sh"]:
        script(repo / "tests" / name, "#!/bin/sh\nexit 0\n")
    for name in ["matrix.py", "compile.py", "report.py"]:
        (repo / "tests/bar" / name).write_text("pass\n")
    version = PIN["llvm_tag"].removeprefix("llvmorg-")
    for name in ["tonic", "clang"]:
        script(repo / "bin" / name, f"#!/bin/sh\necho 'clang version {version}'\n")
    script(repo / "bin/node", "#!/bin/sh\nexit 0\n")
    (repo / "archive").write_bytes(b"archive")
    script(repo / "update", """#!/bin/sh
echo "$@" >> update.calls
if [ -n "${UPDATE_FAIL:-}" ]; then
    echo "failed: llvm"
    exit 1
fi
for component in llvm glibc musl mingw linux macos zlib zstd sqlite box2d; do
    if [ "$component" = "${UPDATE_DROP:-}" ]; then continue; fi
    echo "ok: $component"
done
""")
    results = repo / "results"
    env = dict(os.environ, PATH=f"{repo / 'bin'}{os.pathsep}{os.environ['PATH']}",
               GITHUB_RUN_ID="123", GITHUB_RUN_ATTEMPT="1", GITHUB_SHA=COMMIT)

    def update(arguments, extra=None):
        context = dict(env)
        if extra:
            context.update(extra)
        return subprocess.run([repo / "tests/bar/update.sh", repo / "bin/tonic", results, *arguments],
                              cwd=repo, env=context, capture_output=True, text=True)

    stale = results / "update.json"
    results.mkdir()
    stale.write_text("{}")
    proc = update(["--strict"], {"UPDATE_FAIL": "1"})
    assert proc.returncode and "R7 update" in proc.stderr and not stale.exists(), proc.stderr
    proc = update(["--strict"], {"UPDATE_DROP": "llvm"})
    assert proc.returncode and "R7 components" in proc.stderr and not stale.exists(), proc.stderr
    proc = update(["--strict"])
    assert proc.returncode == 0, proc.stderr
    evidence = json.loads(stale.read_text())
    assert evidence == dict(run="123", attempt="1", sha=COMMIT,
                            host=(results / "host").read_text().strip(),
                            compiler=(results / "tonic.sha256").read_text().strip())
    assert (results / "update.exit").read_text().strip() == "0"
    (repo / "update.calls").write_text("")
    early = dict(env, TONIC_BAR_EARLY_UPDATE="1", TONIC_BAR_REUSE="1")

    def bar():
        return subprocess.run([repo / "tests/bar.sh", repo / "bin/tonic", repo / "bin/clang",
                               repo / "archive", repo / "work", results],
                              cwd=repo, env=early, capture_output=True, text=True)

    proc = bar()
    assert proc.returncode == 0, proc.stderr[-1000:]
    assert (repo / "update.calls").read_text() == ""
    assert json.loads((results / "compile.time").read_text()) >= 0
    script(repo / "bin/tonic", f"#!/bin/sh\necho 'clang version {version} '\n")
    (repo / "tests/bar/report.py").write_text("print('reported')\n")
    proc = bar()
    assert proc.returncode and "R7 update evidence" in proc.stderr, proc.stderr[-1000:]
    assert "reported" in proc.stdout, proc.stdout


def main(root):
    separator_rule()
    for case in (suite_rows_fixture, early_update_fixture):
        with tempfile.TemporaryDirectory() as workspace:
            case(Path(workspace))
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
        for job_id in range(6):
            assert (case / f"cores-{job_id}").read_text() == "12\n"
        assert publish.returncode == 0, publish.stderr
        assert (case / "summary.md").read_text() == publish.stdout == (case / "scoreboard.md").read_text()
    for mode in ("good", "bad"):
        proc = subprocess.run([sys.executable, "-B", __file__, mode, root], capture_output=True, text=True)
        assert proc.returncode == (mode == "bad"), proc.stderr
        assert ("R3 object comparison failed" in proc.stderr) == (mode == "bad"), proc.stderr
    fixture(root)
    check(root)
    tests = [
        ("matrix.json", '"aarch64be-linux-gnu": {"hello": {"sha256": "' + GOOD,
         '"aarch64be-linux-gnu": {"hello": {"sha256": "' + BAD, "R2 other target identity"),
        ("matrix.json", '"aarch64-linux-gnu": {"hello": {"sha256": "' + GOOD,
         '"aarch64-linux-gnu": {"hello": {"sha256": "' + BAD, "R2 target identity"),
        ("runs.txt", "aarch64-linux-gnu hello passed", "aarch64-linux-gnu hello unknown", "R1 current execution of"),
        ("runs.txt", "aarch64-linux-gnu hello passed", "aarch64-linux-gnu hello passed extra", "R1 current execution of"),
        ("runs.txt", "aarch64-macos hello passed", "aarch64-macos hello built",
         "R1 current execution on this host (1 of 8 did not pass or were not measured)"),
        ("asan.txt", "aarch64-macos c passed", "aarch64-macos c built", "R6 asan on this host"),
        ("asan.txt", f"x86_64-linux-musl pie passed {GOOD}\n", "", "R6 asan support (missing x86_64-linux-musl pie)"),
        ("asan.txt", f"x86_64-linux-musl mismatch passed {GOOD}\n", "", "R2 asan digests"),
        ("tsan.txt", "aarch64-linux-gnu.2.38 new passed", "aarch64-linux-gnu.2.38 new failed(1)", "R6 tsan support"),
        ("ubsan.txt", f"x86_64-linux-musl pie passed {GOOD}", f"x86_64-linux-musl pie passed {BAD}", "R2 ubsan identity"),
        ("tsan.txt", "aarch64-macos c passed", f"aarch64-macos other passed {GOOD}\naarch64-macos c passed",
         "R6 tsan support (unlisted aarch64-macos other)"),
        ("build.json", "stage2.yml", "stage1.yml", "R4/R5 stage 2 release"),
        ("build.json", "stage2.yml", "test.yml", "R4/R5 stage 2 release"),
        ("build.json", '"id": 123', '"id": 124', "R4/R5 package source"),
        ("build.json", COMMIT, "0" * 40, "R4/R5 package source"),
        ("build.json", HOSTS[0], HOSTS[1], "R4/R5 package host"),
        ("build.json", '"compiler": "' + GOOD, '"compiler": "' + BAD, "R4/R5 compiler"),
        ("build.json", '"archive": "' + GOOD, '"archive": "' + BAD, "R4/R5 archive"),
        ("build.json", '"attempt": 1', '"attempt": 2', "R4/R5 package attempt (the package is of attempt 2, and the newest is of attempt 1)"),
        ("build.json", '"attempt": 1', '"attempt": true', "R4/R5 package attempt"),
        ("build.json", '"builder": "aarch64-macos"', '"builder": "x86_64-macos"', "R7 build manifest"),
        ("archive.sha256", GOOD, "bad", "R4/R5 archive"),
        ("run.json", "stage2", "stage1", "R4/R5 package source", None),
        ("run.json", '"attempt": 1', '"attempt": 2', "R7 build run attempt", None),
        ("run.json", '"attempts"', '"other"', "R7 build run attempt", None),
        ("compiles.json", '"clang": "' + GOOD, '"clang": "' + BAD, "R3 sqlite"),
        ("compiles.json", '"0": {', '"0": {"mismatch": true,', "R3 sqlite"),
        ("matrix.json", '"aarch64-linux-gnu": {"hello": {"sha256"', '"aarch64-linux-gnu": {"hello": {"missing"', "R1 current targets"),
        ("matrix.json", '"aarch64-linux-gnu": {"hello": {"sha256"', '"aarch64-linux-gnu": {"hello": {"missing"', "R2 target identity"),
        ("matrix.json", '"aarch64-linux-gnu.2.17.0": {"sha256"', '"aarch64-linux-gnu.2.17.0": {"error"', "R1 current glibc"),
        ("matrix.json", '"aarch64-linux-gnu.2.17.0": {"sha256"', '"aarch64-linux-gnu.2.17.0": {"error"', "R2 glibc identity"),
        ("runs.txt", "aarch64-linux-gnu hello passed", "aarch64-linux-gnu hello failed", "R1 current execution of aarch64-linux-gnu hello"),
        ("runs.txt", "aarch64-linux-gnu hello passed\n", "", "R1 current execution coverage"),
        ("matrix.json", '"ar": ""', '"ar": "error"', "R1 tools"),
        ("matrix.json", '"prebuilt": []', '"prebuilt": ["crt.o"]', "R1 prebuilt"),
        ("matrix.json", '"reused": 4', '"reused": 3', "R1 cache"),
        ("matrix.json", '"cold": ""', '"cold": "error"', "R1 cache"),
        ("matrix.json", '"warm": ""', '"warm": "error"', "R1 cache"),
        ("programs.txt", GOOD, BAD, "R2 programs"),
        ("programs.txt", "hello", "unknown", "R2 programs"),
        ("ubsan.txt", GOOD, BAD, "R2 ubsan"),
        ("asan.txt", GOOD, BAD, "R2 asan"),
        ("tsan.txt", GOOD, BAD, "R2 tsan"),
        ("asan.txt", "aarch64-macos c passed " + GOOD, "aarch64-macos c passed " + BAD, "GetModuleFileNameW",
         "x86_64-windows"),
        ("tsan.txt", "aarch64-macos c passed " + GOOD, "aarch64-macos c passed " + BAD, "GetModuleFileNameW",
         "aarch64-windows"),
        ("compiles.json", '"cxx": {"hashes": {', '"cxx": {"hashes": {"extra": {"tonic": "x", "clang": "x"},', "R3 cxx"),
        ("compiles.json", '"124": {', '"124": {"mismatch": true,', "R3 real"),
        ("matrix.json", '"glibc": {"aarch64-linux-gnu.2.17.0": {"sha256": "' + GOOD,
         '"glibc": {"aarch64-linux-gnu.2.17.0": {"sha256": "' + BAD, "R2 glibc"),
        ("programs.txt", "hello ", "missing ", "R1 release targets"),
        ("programs.txt", GOOD, "bad", "R2 programs"),
        ("host", HOSTS[0], "unknown", "wrong host"),
        ("baseline.txt", "ThinLTO + PGO", "Release", "R3/R4 baseline"),
        ("baseline.txt", "Linux-ARM64", "Linux-X64", "R3/R4 baseline", "aarch64-linux"),
        ("asan.txt", "passed", "failed", "R6 asan"),
        ("tsan.txt", "passed", "failed", "R6 tsan"),
        ("ubsan.txt", "passed", "failed", "R6 ubsan"),
        ("asan.txt", "rejected", "accepted", "R6 ASan rejection"),
        ("tsan-negative.txt", "rejected", "accepted", "R6 TSan rejection"),
        ("update.log", "ok: llvm", "ok: unrelated", "R7 components"),
        ("update.log", "ok: llvm\n", "", "R7 components"),
        ("update.log", "ok: llvm", "differs: llvm", "R7 components"),
        ("update.exit", "0", "1", "R7 update"),
        ("update.json", '"run": "123"', '"run": "124"', "R7 update evidence"),
        ("update.json", '"attempt": "1"', '"attempt": "2"', "R4/R5 package attempt (the results are of attempt 2, and the newest tests are of attempt 1)"),
        ("update.json", '"attempt": "1"', '"attempt": "x"', "R7 update evidence"),
        ("update.json", COMMIT, "0" * 40, "R7 update evidence"),
        ("update.json", HOSTS[0], HOSTS[1], "R7 update evidence"),
        ("update.json", GOOD, BAD, "R7 update evidence"),
        ("run.json", "success", "failure", "R7 CI", None),
        ("baseline.txt", "Sema.cpp", "untrained", "R3/R4 baseline", "x86_64-windows"),
    ]
    informed = [
        ("matrix.json", '"aarch64be-linux-gnu.2.17.0": {', '"unknown": {', "R1 other glibc"),
        ("runs.txt", "aarch64-freebsd hello passed", "aarch64-freebsd hello unknown", "R1 other execution"),
        ("runs.txt", "aarch64-freebsd hello passed", "aarch64-freebsd hello passed extra", "R1 other execution"),
        ("runs.txt", "aarch64-freebsd hello passed", "aarch64-freebsd hello failed",
         "R1 other execution (1 of 710 did not pass or were not measured)"),
        ("runs.txt", "aarch64be-linux-gnu hello passed\n", "", "R1 other execution"),
        ("matrix.json", '"aarch64be-linux-gnu": {"hello": {"sha256"', '"aarch64be-linux-gnu": {"hello": {"missing"',
         "R1 other targets (1 of 235 did not pass or were not measured)"),
        ("matrix.json", '"aarch64be-linux-gnu": {"hello": {"sha256"', '"aarch64be-linux-gnu": {"hello": {"missing"',
         "R2 other target coverage"),
        ("matrix.json", '"aarch64be-linux-gnu.2.17.0": {"sha256"', '"aarch64be-linux-gnu.2.17.0": {"error"', "R1 other glibc"),
        ("matrix.json", '"aarch64be-linux-gnu.2.17.0": {"sha256"', '"aarch64be-linux-gnu.2.17.0": {"error"',
         "R2 other glibc coverage"),
        ("sizes.json", "55000000", "0", "R5 sizes"),
        ("sizes.json", '"lib/file-0": 16000000, ', '', "R5 largest files"),
        ("sizes.json", '"lib/file-0": 16000000', '"lib/file-0": -1', "R5 largest files"),
        ("compiles.json", '"clang": [1.0]', '"clang": [0.0]', "R4 sqlite samples"),
        ("compiles.json", '"times": {"tonic": [1.0]', '"times": {"other": [1.0]', "R4 sqlite samples"),
        ("compiles.json", json.dumps([10] * 31), json.dumps([10] * 30), "R4 tonic startup samples"),
        ("compiles.json", json.dumps([12] * 31), json.dumps([12] * 30 + [0]), "R4 clang startup samples"),
        ("compiles.json", json.dumps([12] * 31), "[]", "R4 clang startup samples"),
        ("cores-0", "12", "abc", "R7 missing compile job count", None),
        ("cores-0", "12", "0", "R7 missing compile job count", None),
        ("build.json", '"id": 123', '"practice": true, "id": 123', "R4/R5 practice build"),
        ("sizes.json", "55000000", "58000001", "R5 archive", "x86_64-linux"),
        ("sizes.json", "55000000", "102000001", "R5 archive", "x86_64-windows"),
        ("compiles.json", '"tonic": [1.0]', '"tonic": [1.031]', "R4 sqlite"),
        ("compiles.json", json.dumps([10] * 31), json.dumps([12.001] * 31), "R4 startup"),
        ("compiles.json", json.dumps([12] * 31), json.dumps([9] * 31), "R4 startup"),
        ("sizes.json", "55000000", "55000001", "R5 archive"),
        ("sizes.json", "430000000", "430000001", "R5 installed"),
        ("run.json", "13:00:00", "13:00:01", "R7 CI", None),
    ]
    for key in ["cxx", "real"]:
        original = json.loads((root / ("results-" + HOSTS[0]) / "compiles.json").read_text())[key]
        slow = dict(original, times=dict(tonic=[1.04], clang=[1.0]))
        informed.append(("compiles.json", json.dumps(original), json.dumps(slow), f"R4 {key}"))
        slow_pairs = dict(original, times=dict(tonic=[1.04, 1.05, 1.0], clang=[1.0, 1.0, 1.0]))
        informed.append(("compiles.json", json.dumps(original), json.dumps(slow_pairs), f"R4 {key}"))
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
    for case in informed:
        corrupt(root, *case, unmet=True)
    evidence = root / ("results-" + HOSTS[0]) / "update.json"
    saved_evidence = evidence.read_text()
    try:
        evidence.unlink()
        check(root, "R7 update evidence")
    finally:
        evidence.write_text(saved_evidence)
    run_file = root / "run.json"
    saved_run = run_file.read_text()
    try:
        run_file.write_text("{")
        check(root, "R2/R7 invalid build run")
    finally:
        run_file.write_text(saved_run)

    def mutate_run(reason, mutate, live=False):
        data = json.loads(saved_run)
        mutate(data)
        run_file.write_text(json.dumps(data))
        try:
            check(root, reason, live)
        finally:
            run_file.write_text(saved_run)

    mutate_run("duplicate stage 2 build", lambda data: data["jobs"].append(copy.deepcopy(data["jobs"][0])))
    mutate_run("R7 missing build", lambda data: data["jobs"].pop(0))
    mutate_run("R7 malformed build job", lambda data: data["jobs"][0].update(name="build (aarch64-macos, aarch64-macos)"))
    mutate_run("invalid stage 2 result",
               lambda data: data["jobs"][0].update(name="build (x86_64-macos, aarch64-macos, macos-15)"))
    mutate_run("R7 cross step",
               lambda data: data["jobs"][0]["steps"][0].update(name="Cross-compile for x86_64-macos"))
    mutate_run("R7 incomplete build",
               lambda data: data["jobs"][0].update(status="in_progress", conclusion=None))
    cores = [root / f"cores-{job_id}" for job_id in range(6)]
    saved_cores = [path.read_text() for path in cores]
    try:
        for path in cores:
            path.write_text("4\n")
        check(root, unmet="R7 stage 2")
    finally:
        for path, text in zip(cores, saved_cores):
            path.write_text(text)
    paths = [root / "cores-1", root / "cores-4"]
    texts = [path.read_text() for path in paths]
    try:
        paths[0].unlink()
        paths[1].write_text("0\n")
        check(root, unmet="R7 missing compile job count")
    finally:
        for path, text in zip(paths, texts):
            path.write_text(text)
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
    for name, row, expected in [("runs.txt", "aarch64-freebsd hello ", dict(unmet="R1 other runtime coverage")),
                                ("runs.txt", "aarch64-linux-gnu hello ", dict(reason="R1 current runtime coverage")),
                                ("tsan.txt", "", dict(reason="R6 runtime coverage"))]:
        for host in HOSTS:
            path = root / ("results-" + host) / name
            path.write_text(path.read_text().replace(row + "passed", row + "built", 1))
        check(root, **expected)
        for host in HOSTS:
            path = root / ("results-" + host) / name
            path.write_text(path.read_text().replace(row + "built", row + "passed", 1))
    check(root)
    attempts_fixture(root)
    run_file = root / "run.json"
    saved_run = run_file.read_text()
    now = datetime.now(timezone.utc)

    def stamp(moment):
        return moment.strftime("%Y-%m-%dT%H:%M:%SZ")

    live_run = json.loads(saved_run)
    live_run["conclusion"] = None
    live_run["createdAt"] = stamp(now - timedelta(minutes=5))
    live_run["updatedAt"] = stamp(now)
    live_run["jobs"].append(dict(name="compare", status="in_progress", conclusion=None,
                                 databaseId=99, steps=[]))
    try:
        run_file.write_text(json.dumps(live_run))
        output = check(root, live=True)
        assert "conclusion null; final CI time pending" in output
        assert "Predecessor outcomes:" in output and "compare=in_progress" in output
        assert "took" not in output
        check(root, "R7 CI")
    finally:
        run_file.write_text(saved_run)
    live_empty = json.loads(json.dumps(live_run))
    live_empty["conclusion"] = ""
    live_empty["jobs"][-1]["conclusion"] = ""
    try:
        run_file.write_text(json.dumps(live_empty))
        check(root, live=True)
        live_empty["jobs"][-1]["status"] = "completed"
        run_file.write_text(json.dumps(live_empty))
        check(root, "R7 live failed dependency", live=True)
    finally:
        run_file.write_text(saved_run)
    live_bad = json.loads(json.dumps(live_run))
    live_bad["jobs"][-1].update(status="completed", conclusion="failure")
    try:
        run_file.write_text(json.dumps(live_bad))
        check(root, "R7 live failed dependency", live=True)
    finally:
        run_file.write_text(saved_run)
    live_old = json.loads(json.dumps(live_run))
    live_old["createdAt"] = stamp(now - timedelta(minutes=61))
    try:
        run_file.write_text(json.dumps(live_old))
        check(root, unmet="R7 live CI time", live=True)
    finally:
        run_file.write_text(saved_run)
    live_done = json.loads(json.dumps(live_run))
    live_done["conclusion"] = "success"
    try:
        run_file.write_text(json.dumps(live_done))
        check(root, "R7 live conclusion", live=True)
    finally:
        run_file.write_text(saved_run)
    saved_cores = [path.read_text() for path in cores]
    try:
        for path in cores:
            path.write_text("4\n")
        run_file.write_text(json.dumps(live_run))
        check(root, unmet="R7 stage 2", live=True)
    finally:
        for path, text in zip(cores, saved_cores):
            path.write_text(text)
        run_file.write_text(saved_run)
    run = json.loads(saved_run)
    run["jobs"][0]["steps"][0]["completedAt"] = "2026-01-01T12:31:00Z"
    run_file.write_text(json.dumps(run))
    check(root, unmet="R7 stage 2")
    run_file.write_text(saved_run)
    corrupt(root, "cores-0", "12", "", "R7 missing compile job count", None, unmet=True)
    tools = root / ("results-" + HOSTS[0]) / "tools.txt"
    saved_tools = tools.read_text()
    tools.unlink()
    check(root, "R1 tool outputs")
    tools.write_text(saved_tools)
    results = root / ("results-" + HOSTS[0])
    excluded_fixture(root, results / "matrix.json", results / "runs.txt")
    (results / "sizes.json").unlink()
    check(root, unmet="R5 sizes")
    for name in ("asan.txt", "matrix.json", "compiles.json", "runs.txt"):
        path = results / name
        saved = path.read_text()
        path.unlink()
        check(root, "invalid measurement")
        path.write_text(saved)
    (results / "host").unlink()
    check(root, "missing scoreboard")
    print(f"Passed the separator rule, the complete scoreboard and {len(tests)+len(informed)+10} corrupted fixtures")


if __name__ == "__main__":
    if len(sys.argv) > 1:
        compile_fixture(Path(sys.argv[2]), sys.argv[1] == "bad")
    else:
        with tempfile.TemporaryDirectory() as workspace:
            main(Path(workspace))
