#!/usr/bin/env python3
import copy
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import time

PIECE_RUNNER = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else ""
REAL_TONIC = None
args = sys.argv[2:]
if len(args) == 2 and args[0] == "--tonic":
    REAL_TONIC = os.path.abspath(args[1])
elif args:
    print("usage: python3 -B tests/pieces.py <piece-runner> [--tonic <path>]", file=sys.stderr)
    sys.exit(2)

FAKE_TONIC = None
WINDOWS = os.name == "nt"

FAKE_SCRIPT = r'''import os, re, sys

if os.environ.get("SOURCE_DATE_EPOCH") != "0":
    sys.stderr.write("fake tonic: SOURCE_DATE_EPOCH is not 0\n")
    sys.exit(3)

for name in ("LINK", "_LINK_", "LLD_VERSION", "SYM64_THRESHOLD", "MACOSX_DEPLOYMENT_TARGET", "SDKROOT", "CPATH",
             "HOME", "TONIC_CACHE_TRACE"):
    if name in os.environ:
        sys.stderr.write("fake tonic: " + name + " reached a piece build\n")
        sys.exit(3)

if os.name != "nt" and os.environ.get("LD_LIBRARY_PATH") != "/tonic-libraries":
    sys.stderr.write("fake tonic: LD_LIBRARY_PATH did not reach a piece build\n")
    sys.exit(3)

args = sys.argv[2:]
with open(sys.argv[1] + ".log", encoding="utf-8") as handle:
    log = handle.read()
if log:
    with open(log, "a", encoding="utf-8") as handle:
        handle.write(" ".join(args) + "\n")

def tokenize(text):
    tokens = []
    buf = []
    in_token = False
    quote = None
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "\\" and os.name == "nt":
            end = i
            while end < n and text[end] == "\\":
                end += 1
            count = end - i
            in_token = True
            if end < n and text[end] == '"':
                buf.append("\\" * (count // 2))
                if count % 2:
                    buf.append('"')
                    end += 1
            else:
                buf.append("\\" * count)
            i = end
            continue
        if quote:
            if c == "\\" and i + 1 < n:
                buf.append(text[i + 1])
                i += 2
                continue
            if c == quote:
                quote = None
                i += 1
                continue
            buf.append(c)
            i += 1
            continue
        if c in " \t\r\n":
            if in_token:
                tokens.append("".join(buf))
                buf = []
                in_token = False
            i += 1
            continue
        if c in "\"'":
            quote = c
            in_token = True
            i += 1
            continue
        if c == "\\" and i + 1 < n:
            buf.append(text[i + 1])
            in_token = True
            i += 2
            continue
        buf.append(c)
        in_token = True
        i += 1
    if in_token:
        tokens.append("".join(buf))
    return tokens

expanded = []
for a in args:
    if a.startswith("@") and os.path.isfile(a[1:]):
        with open(a[1:], encoding="utf-8") as handle:
            expanded.extend(tokenize(handle.read()))
    else:
        expanded.append(a)
args = expanded
if not args:
    sys.exit(2)
cmd = args[0]
rest = args[1:]

if cmd == "cc":
    out = None
    dep = None
    positional = []
    i = 0
    while i < len(rest):
        a = rest[i]
        if a == "-o" and i + 1 < len(rest):
            out = rest[i + 1]
            i += 2
            continue
        if a == "-MF" and i + 1 < len(rest):
            dep = rest[i + 1]
            i += 2
            continue
        if a in ("-target", "-I", "-isystem", "-include") and i + 1 < len(rest):
            i += 2
            continue
        if a in ("-MD", "-c"):
            i += 1
            continue
        if a.startswith("-"):
            i += 1
            continue
        positional.append(a)
        i += 1
    if not positional or not out:
        sys.stderr.write("fake tonic: bad cc arguments\n")
        sys.exit(2)
    source = positional[-1]
    with open(source, "rb") as handle:
        data = handle.read()
    text = data.decode("utf-8", "replace")
    if any(line.strip() == "FAIL" for line in text.splitlines()):
        sys.exit(1)
    parent = os.path.dirname(out)
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(out, "wb") as handle:
        handle.write(data)
    if dep:
        headers = []
        for line in text.splitlines():
            match = re.match(r'\s*#\s*include\s*"([^"]+)"', line)
            if match:
                headers.append(os.path.join(os.path.dirname(source), match.group(1)))
        target = out.replace("\\", "\\\\").replace(" ", "\\ ").replace("#", "\\#")
        prereqs = [source] + headers
        parent = os.path.dirname(dep)
        if parent:
            os.makedirs(parent, exist_ok=True)
        with open(dep, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(target + ": " + " ".join('"' + p + '"' for p in prereqs) + "\n")
    sys.exit(0)

if cmd == "ar":
    if len(rest) < 2 or rest[0] != "crsD":
        sys.stderr.write("fake tonic: bad ar arguments\n")
        sys.exit(2)
    archive = rest[1]
    parent = os.path.dirname(archive)
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(archive, "wb") as out:
        for member in rest[2:]:
            with open(member, "rb") as handle:
                data = handle.read()
            out.write(b"MEMBER " + os.path.basename(member).encode("utf-8") + b"\n")
            out.write(data)
            if not data.endswith(b"\n"):
                out.write(b"\n")
    sys.exit(0)

sys.stderr.write("fake tonic: unknown command " + cmd + "\n")
sys.exit(2)
'''


def base_env(extra=None):
    env = os.environ.copy()
    env.pop("TONIC_GLOBAL_CACHE_DIR", None)
    env["TONIC_CACHE_TRACE"] = "1"
    for name in ("LINK", "_LINK_", "LLD_VERSION", "SYM64_THRESHOLD", "MACOSX_DEPLOYMENT_TARGET", "SDKROOT", "CPATH"):
        env[name] = "1"
    env["LD_LIBRARY_PATH"] = "/tonic-libraries"
    if extra:
        env.update(extra)
    return env


def host_arch():
    machine = platform.machine().lower()
    return "aarch64" if machine in ("arm64", "aarch64") else "x86_64"


def host_os():
    system = platform.system()
    if system == "Darwin":
        return "macos"
    if system == "Windows":
        return "windows-gnu"
    return "linux-gnu"


def host_target():
    return host_arch() + "-" + host_os()


def other_target():
    other = "x86_64" if host_arch() == "aarch64" else "aarch64"
    return other + "-" + host_os()


def tonic_path():
    return REAL_TONIC if REAL_TONIC else FAKE_TONIC


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def read_count(path):
    if path is None or not os.path.exists(path):
        return 0
    with open(path, encoding="utf-8") as handle:
        return sum(1 for line in handle if line.startswith("cc "))


def recipe_args(cache_root, source_root, recipe, jobs, command_limit):
    result = [
        "run",
        "--root", cache_root,
        "--tonic", tonic_path(),
        "--jobs", str(jobs),
        "--command-limit", str(command_limit),
        "--kind", recipe["kind"],
        "--target", recipe["target"],
        "--identity", recipe["identity"],
        "--source-root", source_root,
    ]
    for compile_spec in recipe.get("compiles", []):
        result += ["--compile", compile_spec["source"], compile_spec["object"]]
        result += compile_spec.get("flags", [])
        result += ["--end"]
    for archive in recipe.get("archives", []):
        result += ["--archive", archive["name"]] + archive.get("objects", []) + ["--end"]
    for command in recipe.get("commands", []):
        result += ["--command"] + command["arguments"] + ["--end"]
    for output in recipe.get("outputs", []):
        result += ["--output", output]
    return result


def invoke_recipe(cache_root, source_root, recipe, jobs=1, command_limit=0, log=None, env_extra=None):
    env = base_env(env_extra)
    with open(FAKE_TONIC + ".log", "w", encoding="utf-8") as handle:
        handle.write(log or "")
    return subprocess.run(
        [PIECE_RUNNER] + recipe_args(cache_root, source_root, recipe, jobs, command_limit),
        capture_output=True,
        encoding="utf-8",
        env=env,
        timeout=180,
    )


def parse_result(stdout):
    digest = None
    path = None
    for line in stdout.splitlines():
        if line.startswith("digest "):
            digest = line.split(" ", 1)[1].strip()
        elif line.startswith("path "):
            path = line.split(" ", 1)[1].strip()
    if not digest or not path:
        raise AssertionError("missing digest/path in output: %r" % stdout)
    return digest, path


def run_recipe(cache_root, source_root, recipe, jobs=1, command_limit=0, log=None, env_extra=None):
    proc = invoke_recipe(cache_root, source_root, recipe, jobs, command_limit, log, env_extra)
    if proc.returncode != 0:
        raise AssertionError(
            "piece runner failed (%d): %s\nstdout: %s\nstderr: %s"
            % (proc.returncode, " ".join(recipe_args(cache_root, source_root, recipe, jobs, command_limit)),
               proc.stdout, proc.stderr)
        )
    digest, path = parse_result(proc.stdout)
    return digest, path, proc.stderr


def expect_build(cache_root, source_root, recipe, log=None, jobs=1, command_limit=0):
    before = read_count(log)
    result = run_recipe(cache_root, source_root, recipe, jobs, command_limit, log)
    if log is not None:
        check(read_count(log) > before, "expected a compile build, log unchanged")
    else:
        check(" build " in result[2], "expected cache trace build, got: %s" % result[2])
    return result


def expect_hit(cache_root, source_root, recipe, log=None, jobs=1, command_limit=0):
    before = read_count(log)
    result = run_recipe(cache_root, source_root, recipe, jobs, command_limit, log)
    if log is not None:
        check(read_count(log) == before, "cache hit ran compiles (%d -> %d)" % (before, read_count(log)))
    else:
        check(" hit " in result[2], "expected cache trace hit, got: %s" % result[2])
    return result


def mentions(text, path):
    if WINDOWS:
        return path.replace("\\", "/").lower() in text.replace("\\", "/").lower()
    return path in text


def has_weird(path):
    return " " in path and any(ord(c) > 127 for c in path)


def archive_members(path):
    if REAL_TONIC:
        proc = subprocess.run([REAL_TONIC, "ar", "t", path], capture_output=True, encoding="utf-8", timeout=60)
        check(proc.returncode == 0, "ar t failed: %s" % proc.stderr)
        return [line.strip() for line in proc.stdout.splitlines()
                if line.strip()]
    with open(path, "rb") as handle:
        data = handle.read()
    members = []
    for line in data.splitlines():
        if line.startswith(b"MEMBER "):
            members.append(line[len(b"MEMBER "):].decode("utf-8"))
    return members


def make_recipe(compiles, archive_name, outputs=None, target=None, kind="musl-libc", identity="tonic-piece-test-1"):
    return {
        "kind": kind,
        "target": host_target() if target is None else target,
        "identity": identity,
        "compiles": compiles,
        "archives": [{"name": archive_name, "objects": [c["object"] for c in compiles]}],
        "commands": [],
        "outputs": [archive_name] if outputs is None else outputs,
    }


def test_basic_archive_and_jobs():
    with tempfile.TemporaryDirectory() as temp:
        source_root = os.path.join(temp, "source tree café 文")
        cache1 = os.path.join(temp, "cache un é 文")
        cache2 = os.path.join(temp, "cache deux à 文")
        for directory in (source_root, cache1, cache2):
            os.makedirs(directory)
        source1 = os.path.join(source_root, "unité un.c")
        source2 = os.path.join(source_root, "unité deux.c")
        with open(source1, "w", encoding="utf-8") as handle:
            handle.write("int one(void) { return 1; }\n")
        with open(source2, "w", encoding="utf-8") as handle:
            handle.write("int two(void) { return 2; }\n")
        archive_name = "lib pièce 文.a"
        recipe = make_recipe(
            [
                {"source": "@root@/unité un.c", "object": "deux.o", "flags": ["-O2", "-DMARK=1"]},
                {"source": "@root@/unité deux.c", "object": "un.o", "flags": ["-O2"]},
            ],
            archive_name,
        )
        recipe["archives"][0]["objects"] = ["deux.o", "un.o"]
        for path in (source_root, cache1, cache2, source1, source2):
            check(has_weird(path), "path lacks space/non-ASCII: %r" % path)
        log1 = None if REAL_TONIC else os.path.join(temp, "log-one.txt")
        log2 = None if REAL_TONIC else os.path.join(temp, "log-two.txt")
        _, path1, _ = expect_build(cache1, source_root, recipe, log1, jobs=1)
        _, path2, _ = expect_build(cache2, source_root, recipe, log2, jobs=4)
        check(has_weird(path1) and has_weird(path2), "cache work path lacks space/non-ASCII: %r" % path1)
        archive1 = os.path.join(path1, archive_name)
        archive2 = os.path.join(path2, archive_name)
        with open(archive1, "rb") as handle:
            bytes1 = handle.read()
        with open(archive2, "rb") as handle:
            bytes2 = handle.read()
        check(bytes1 == bytes2, "jobs 1 and 4 archives differ")
        check(archive_members(archive1) == ["deux.o", "un.o"], "archive member order wrong: %r" % archive_members(archive1))
        if log1 is not None:
            check(read_count(log1) == 2, "jobs 1 compiled %d sources" % read_count(log1))
            check(read_count(log2) == 2, "jobs 4 compiled %d sources" % read_count(log2))


def test_hits_and_invalidation():
    with tempfile.TemporaryDirectory() as temp:
        source_root = os.path.join(temp, "racine source é 文")
        cache_root = os.path.join(temp, "cache racine é 文")
        os.makedirs(source_root)
        os.makedirs(cache_root)
        header = os.path.join(source_root, "en-tête file.h")
        source = os.path.join(source_root, "unité file.c")
        with open(header, "w", encoding="utf-8") as handle:
            handle.write("int header_value(void) { return 3; }\n")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write('#include "en-tête file.h"\nint unit(void) { return header_value(); }\n')
        archive_name = "lib testé.a"
        log = None if REAL_TONIC else os.path.join(temp, "fake log.txt")
        recipe = make_recipe(
            [{"source": "@root@/unité file.c", "object": "unit.o", "flags": ["-O2"]}],
            archive_name,
        )
        r0 = expect_build(cache_root, source_root, recipe, log)
        r0_hit = expect_hit(cache_root, source_root, recipe, log)
        check(r0_hit[0] == r0[0] and r0_hit[1] == r0[1], "same recipe did not hit")

        changed = copy.deepcopy(recipe)
        changed["compiles"][0]["flags"] = ["-O2", "-DMARK=2"]
        r_flag = expect_build(cache_root, source_root, changed, log)
        check(r_flag[0] != r0[0], "changed flag did not miss")

        changed = copy.deepcopy(recipe)
        changed["target"] = other_target()
        r_target = expect_build(cache_root, source_root, changed, log)
        check(r_target[0] != r0[0] and r_target[0] != r_flag[0], "changed target did not miss")

        changed = copy.deepcopy(recipe)
        changed["kind"] = "musl-libc-other"
        r_kind = expect_build(cache_root, source_root, changed, log)
        check(r_kind[0] not in (r0[0], r_flag[0], r_target[0]), "changed kind did not miss")

        changed = copy.deepcopy(recipe)
        changed["identity"] = "tonic-piece-test-2"
        r_identity = expect_build(cache_root, source_root, changed, log)
        check(r_identity[0] not in (r0[0], r_flag[0], r_target[0], r_kind[0]), "changed identity did not miss")

        with open(header, "w", encoding="utf-8") as handle:
            handle.write("int header_value(void) { return 9; }\n")
        r_header = expect_build(cache_root, source_root, recipe, log)
        check(r_header[0] != r0[0], "edited depfile header did not miss")
        expect_hit(cache_root, source_root, recipe, log)

        stat = os.stat(source)
        os.utime(source, ns=(stat.st_atime_ns + 5_000_000_000, stat.st_mtime_ns + 5_000_000_000))
        r_touch = expect_hit(cache_root, source_root, recipe, log)
        check(r_touch[0] == r_header[0], "touched unchanged source changed digest")


def test_moved_source_tree():
    with tempfile.TemporaryDirectory() as temp:
        source_root = os.path.join(temp, "source première é")
        cache_root = os.path.join(temp, "cache déplacée 文")
        os.makedirs(source_root)
        os.makedirs(cache_root)
        header = os.path.join(source_root, "header é.h")
        source = os.path.join(source_root, "unité.c")
        with open(header, "w", encoding="utf-8") as handle:
            handle.write("int moved_value(void) { return 4; }\n")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write('#include "header é.h"\nint moved(void) { return moved_value(); }\n')
        recipe = make_recipe(
            [{"source": "@root@/unité.c", "object": "moved.o", "flags": ["-O2", "-I@root@"]}],
            "lib déplacée.a",
        )
        log = None if REAL_TONIC else os.path.join(temp, "moved log.txt")
        r0 = expect_build(cache_root, source_root, recipe, log)
        moved = os.path.join(temp, "source déplacée 文")
        os.rename(source_root, moved)
        r1 = expect_hit(cache_root, moved, recipe, log)
        check(r1[0] == r0[0] and r1[1] == r0[1], "moved source tree did not hit")


def test_failure():
    with tempfile.TemporaryDirectory() as temp:
        source_root = os.path.join(temp, "source échec é 文")
        cache_root = os.path.join(temp, "cache échec à 文")
        os.makedirs(source_root)
        os.makedirs(cache_root)
        source = os.path.join(source_root, "failing unit.c")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("FAIL\n")
        archive_name = "lib échec.a"
        recipe = make_recipe(
            [{"source": "@root@/failing unit.c", "object": "fail.o", "flags": ["-O2"]}],
            archive_name,
        )
        log = None if REAL_TONIC else os.path.join(temp, "fail log.txt")
        proc = invoke_recipe(cache_root, source_root, recipe, jobs=1, log=log)
        check(proc.returncode != 0, "failing compile unexpectedly succeeded")
        combined = proc.stdout + proc.stderr
        check("exit status 1" in combined, "failure missing exit status: %s" % combined)
        check("cc" in combined, "failure missing command line: %s" % combined)
        output_dir = os.path.join(cache_root, "o")
        check(os.path.isdir(output_dir) and len(os.listdir(output_dir)) == 0,
              "failed build published an output directory")

        with open(source, "w", encoding="utf-8") as handle:
            handle.write("int fixed(void) { return 5; }\n")
        fix_log = None if REAL_TONIC else os.path.join(temp, "fix log.txt")
        before = read_count(fix_log)
        fixed = expect_build(cache_root, source_root, recipe, fix_log)
        if fix_log is not None:
            check(read_count(fix_log) == before + 1, "fixed build compiled more than once")
        check(len(os.listdir(output_dir)) == 1, "fixed build published wrong count")
        expect_hit(cache_root, source_root, recipe, fix_log)

        cache2 = os.path.join(temp, "cache échec deux 文")
        os.makedirs(cache2)
        with open(os.path.join(source_root, "fail un.c"), "w", encoding="utf-8") as handle:
            handle.write("FAIL\n")
        with open(os.path.join(source_root, "fail deux.c"), "w", encoding="utf-8") as handle:
            handle.write("FAIL\n")
        recipe2 = make_recipe(
            [
                {"source": "@root@/fail un.c", "object": "f1.o", "flags": []},
                {"source": "@root@/fail deux.c", "object": "f2.o", "flags": []},
            ],
            "lib fail.a",
        )
        log2 = None if REAL_TONIC else os.path.join(temp, "fail two log.txt")
        proc2 = invoke_recipe(cache2, source_root, recipe2, jobs=4, log=log2)
        check(proc2.returncode != 0, "two failing compiles unexpectedly succeeded")
        combined2 = proc2.stdout + proc2.stderr
        status_lines = [line for line in combined2.splitlines() if "exit status" in line]
        check(len(status_lines) == 1, "expected one clear error, got %d: %s" % (len(status_lines), combined2))
        check("cc" in status_lines[0], "parallel failure missing command: %s" % status_lines[0])
        output_dir2 = os.path.join(cache2, "o")
        check(os.path.isdir(output_dir2) and len(os.listdir(output_dir2)) == 0,
              "parallel failed build published an output directory")


def test_response_file():
    with tempfile.TemporaryDirectory() as temp:
        source_root = os.path.join(temp, "source réponse é 文")
        cache_unlimited = os.path.join(temp, "cache illimitée é 文")
        cache_limited = os.path.join(temp, "cache limitée à 文")
        for directory in (source_root, cache_unlimited, cache_limited):
            os.makedirs(directory)
        source = os.path.join(source_root, "unité réponse.c")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("int response_unit(void) { return 6; }\n")
        archive_name = "lib réponse é.a"
        copy_name = "copie réponse é.a"
        recipe = make_recipe(
            [{"source": "@root@/unité réponse.c", "object": "unit.o", "flags": ["-O2"]}],
            archive_name,
            outputs=[archive_name, copy_name],
        )
        recipe["commands"] = [{"arguments": ["ar", "crsD", "@work@/" + copy_name, "@work@/obj/unit.o"]}]
        log_unlimited = None if REAL_TONIC else os.path.join(temp, "unlimited log.txt")
        log_limited = None if REAL_TONIC else os.path.join(temp, "limited log.txt")
        r0 = expect_build(cache_unlimited, source_root, recipe, log_unlimited, command_limit=0)
        r1 = expect_build(cache_limited, source_root, recipe, log_limited, command_limit=5)
        check(r0[0] == r1[0], "command limit changed digest")
        for name in (archive_name, copy_name):
            with open(os.path.join(r0[1], name), "rb") as handle:
                first = handle.read()
            with open(os.path.join(r1[1], name), "rb") as handle:
                second = handle.read()
            check(first == second, "%s differs with response files" % name)
        if log_limited is not None:
            with open(log_limited, encoding="utf-8") as handle:
                limited_text = handle.read()
            with open(log_unlimited, encoding="utf-8") as handle:
                unlimited_text = handle.read()
            check(" @" in limited_text, "limited run did not log a response file: %s" % limited_text)
            check(" @" not in unlimited_text, "unlimited run used a response file: %s" % unlimited_text)


def test_object_names():
    proc = subprocess.run(
        [PIECE_RUNNER, "object-name", "a/x.c", "b/X.c", "c/x.c"],
        capture_output=True,
        encoding="utf-8",
        timeout=60,
    )
    check(proc.returncode == 0, "object-name failed: %s" % proc.stderr)
    names = proc.stdout.splitlines()
    check(names == ["x.o", "b_X.o", "c_x.o"], "object names wrong: %r" % names)


def test_source_outside_root():
    with tempfile.TemporaryDirectory() as temp:
        source_root = os.path.join(temp, "root é 文")
        outside_dir = os.path.join(temp, "dehors é à")
        cache_root = os.path.join(temp, "cache dehors 文")
        for directory in (source_root, outside_dir, cache_root):
            os.makedirs(directory)
        outside = os.path.join(outside_dir, "outside unit é.c")
        with open(outside, "w", encoding="utf-8") as handle:
            handle.write("int outside(void) { return 8; }\n")
        recipe = make_recipe(
            [{"source": outside, "object": "outside.o", "flags": []}],
            "lib outside.a",
        )
        log = None if REAL_TONIC else os.path.join(temp, "outside log.txt")
        proc = invoke_recipe(cache_root, source_root, recipe, log=log)
        check(proc.returncode != 0, "source outside sourceRoot unexpectedly succeeded")
        combined = proc.stdout + proc.stderr
        check(mentions(combined, outside), "outside-root error missing source path: %s" % combined)
        if log is not None:
            check(read_count(log) == 0, "outside-root error ran a compile")
        output_dir = os.path.join(cache_root, "o")
        check(os.path.isdir(output_dir) and len(os.listdir(output_dir)) == 0,
              "outside-root error published an output directory")


def test_c_and_assembly_archive():
    with tempfile.TemporaryDirectory() as temp:
        source_root = os.path.join(temp, "source asm é 文")
        cache_root = os.path.join(temp, "cache asm é 文")
        os.makedirs(source_root)
        os.makedirs(cache_root)
        c_source = os.path.join(source_root, "unité c.c")
        asm_source = os.path.join(source_root, "unité asm.s")
        with open(c_source, "w", encoding="utf-8") as handle:
            handle.write("int c_unit(void) { return 7; }\n")
        prefix = "_" if platform.system() == "Darwin" else ""
        with open(asm_source, "w", encoding="utf-8") as handle:
            handle.write(
                ".text\n.globl %sasm_unit\n%sasm_unit:\n  ret\n"
                % (prefix, prefix)
            )
        archive_name = "lib asm é.a"
        recipe = make_recipe(
            [
                {"source": "@root@/unité c.c", "object": "c_unit.o", "flags": ["-O2"]},
                {"source": "@root@/unité asm.s", "object": "asm_unit.o", "flags": []},
            ],
            archive_name,
        )
        recipe["archives"][0]["objects"] = ["asm_unit.o", "c_unit.o"]
        log = None if REAL_TONIC else os.path.join(temp, "asm log.txt")
        _, path, _ = expect_build(cache_root, source_root, recipe, log, jobs=2)
        archive = os.path.join(path, archive_name)
        check(archive_members(archive) == ["asm_unit.o", "c_unit.o"],
              "archive members wrong: %r" % archive_members(archive))
        if REAL_TONIC:
            with open(archive, "rb") as handle:
                data = handle.read()
            for name in ("c_unit", "asm_unit"):
                check((prefix + name).encode() + b"\0" in data, "the archive does not name %s" % name)


def test_nested_outputs():
    with tempfile.TemporaryDirectory() as temp:
        source_root = os.path.join(temp, "source nested é 文")
        cache_root = os.path.join(temp, "cache nested é 文")
        os.makedirs(source_root)
        os.makedirs(cache_root)
        with open(os.path.join(source_root, "start.c"), "w", encoding="utf-8") as handle:
            handle.write("int start_unit(void) { return 3; }\n")
        recipe = make_recipe(
            [{"source": "@root@/start.c", "object": "@work@/variant-1/start.o", "flags": ["-O2"]}],
            "variant-1/lib start.a",
            outputs=["variant-1/start.o", "variant-1/lib start.a"],
        )
        recipe["archives"][0]["objects"] = ["@work@/variant-1/start.o"]
        log = None if REAL_TONIC else os.path.join(temp, "nested log.txt")
        _, path, _ = expect_build(cache_root, source_root, recipe, log)
        check(os.path.isfile(os.path.join(path, "variant-1", "start.o")), "nested object output missing")
        archive = os.path.join(path, "variant-1", "lib start.a")
        check(archive_members(archive) == ["start.o"], "nested archive members wrong: %r" % archive_members(archive))
        expect_hit(cache_root, source_root, recipe, log)
        for bad in ("@work@/../escape.o", "@work@/a//b.o", "@work@/", "@work@//abs.o"):
            bad_recipe = make_recipe(
                [{"source": "@root@/start.c", "object": bad, "flags": []}],
                "bad.a",
                outputs=["bad.a"],
            )
            proc = subprocess.run(
                [PIECE_RUNNER] + recipe_args(cache_root, source_root, bad_recipe, 1, 0),
                capture_output=True,
                encoding="utf-8",
                timeout=60,
                env=base_env(),
            )
            check(proc.returncode != 0, "invalid object name %r was accepted" % bad)


TESTS = [
    test_basic_archive_and_jobs,
    test_hits_and_invalidation,
    test_moved_source_tree,
    test_failure,
    test_response_file,
    test_object_names,
    test_source_outside_root,
    test_c_and_assembly_archive,
    test_nested_outputs,
]


def main():
    global FAKE_TONIC
    if not PIECE_RUNNER or not os.path.exists(PIECE_RUNNER):
        print("usage: python3 -B tests/pieces.py <piece-runner> [--tonic <path>]", file=sys.stderr)
        return 2
    if REAL_TONIC and not os.path.exists(REAL_TONIC):
        print("real tonic not found: %s" % REAL_TONIC, file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory() as fake_temp:
        fake_dir = os.path.join(fake_temp, "fake tonic café 文")
        os.makedirs(fake_dir)
        FAKE_TONIC = os.path.join(fake_dir, "tonic.exe" if WINDOWS else "tonic")
        shutil.copy(PIECE_RUNNER, FAKE_TONIC)
        for extension, text in ((".py", FAKE_SCRIPT), (".python", sys.executable)):
            with open(FAKE_TONIC + extension, "w", encoding="utf-8", newline="\n") as handle:
                handle.write(text)
        failed = 0
        for test in TESTS:
            started = time.monotonic()
            try:
                test()
                print("ok %s (%.2fs)" % (test.__name__, time.monotonic() - started), flush=True)
            except Exception as error:
                failed += 1
                print("FAIL %s: %s" % (test.__name__, error), file=sys.stderr, flush=True)
        return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
