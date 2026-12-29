#!/usr/bin/env python3
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

CACHE_TEST = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else ""
WINDOWS = os.name == "nt"

# Digests produced by a tiny reference program compiled against
# llvm-project/third-party/siphash/include/siphash/SipHash.h. It feeds Zig's
# Cache.zig hash sequence (key 02e9fafee0958155f55a15cb4af40009, SipHash128(1,3),
# version tag, length-prefixed bytes, little-endian integers, list count) into
# siphash<1,3>; file vectors hash the file bytes directly with the same key.
EXPECTED = {
    ("bytes", "hello"): "b425651c8c0b085706637a4d33e879cb",
    ("uint", "42"): "a17b1371898d98355884ced6750c262d",
    ("string", "flag=1"): "8e93abfb7c8ccd59b14e96fc0d60bbb6",
    ("list", ("ab", "c")): "ff94af76ad135938edc71e62f8d9e45d",
    ("list", ("a", "bc")): "8799b643889643d737da2a3e452c7a08",
    ("combined",): "37707414a71721dd81a1ddb1cc144115",
    ("file", "hello cache\n"): "aacdd94087878a3675e819acd3475903",
    ("file", ""): "cf1584fc7d0d7b3e683e3a99d749552a",
}


def base_env(extra=None):
    env = os.environ.copy()
    env.pop("TONIC_GLOBAL_CACHE_DIR", None)
    env.pop("TONIC_CACHE_TRACE", None)
    if extra:
        env.update(extra)
    return env


def invoke(args, env=None, timeout=60, cwd=None):
    return subprocess.run(
        [CACHE_TEST] + args,
        capture_output=True,
        encoding="utf-8",
        env=base_env(env),
        timeout=timeout,
        cwd=cwd,
    )


def get_args(root, extra, use_env=False):
    args = [CACHE_TEST, "get"]
    if not use_env:
        args += ["--root", root]
    args += extra
    return args


def run_get(root, extra, env=None, timeout=60, use_env=False):
    proc = invoke(
        (["get"] if use_env else ["get", "--root", root]) + extra,
        env=env,
        timeout=timeout,
    )
    if proc.returncode != 0:
        raise AssertionError(
            "get failed (%d): %s\nstdout: %s\nstderr: %s"
            % (proc.returncode, " ".join(extra), proc.stdout, proc.stderr)
        )
    return parse_result(proc.stdout)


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


def run_key(extra):
    with tempfile.TemporaryDirectory() as temp:
        root = os.path.join(temp, "cache")
        proc = invoke(["key", "--root", root] + extra)
        if proc.returncode != 0:
            raise AssertionError("key failed: %s\n%s" % (" ".join(extra), proc.stderr))
        return proc.stdout.strip()


def read_count(path):
    if not os.path.exists(path):
        return 0
    with open(path, "r", encoding="utf-8") as handle:
        return len(handle.readlines())


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def mentions(text, path):
    if WINDOWS:
        return path.replace("\\", "/").lower() in text.replace("\\", "/").lower()
    return path in text


def lock(handle, exclusive=True):
    if WINDOWS:
        import msvcrt
        handle.seek(0)
        msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK if exclusive else msvcrt.LK_UNLCK, 1)
    else:
        import fcntl
        fcntl.lockf(handle, fcntl.LOCK_EX if exclusive else fcntl.LOCK_UN)


def open_removable(path):
    if not WINDOWS:
        return open(path, "r+b")
    import ctypes
    import msvcrt
    from ctypes import wintypes
    create = ctypes.WinDLL("kernel32", use_last_error=True).CreateFileW
    create.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    create.restype = wintypes.HANDLE
    read_write, share_all, open_existing = 0xC0000000, 7, 3
    handle = create(path, read_write, share_all, None, open_existing, 0, None)
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    return os.fdopen(msvcrt.open_osfhandle(handle, os.O_RDWR | os.O_BINARY), "r+b")


def test_fixed_vectors():
    check(run_key(["--bytes", "hello"]) == EXPECTED[("bytes", "hello")], "bytes vector")
    check(run_key(["--uint", "42"]) == EXPECTED[("uint", "42")], "uint vector")
    check(run_key(["--string", "flag=1"]) == EXPECTED[("string", "flag=1")], "string vector")
    check(run_key(["--list", "ab", "c"]) == EXPECTED[("list", ("ab", "c"))], "list ab c vector")
    check(run_key(["--list", "a", "bc"]) == EXPECTED[("list", ("a", "bc"))], "list a bc vector")
    check(run_key(["--list", "ab", "c"]) != run_key(["--list", "a", "bc"]), "list boundary")
    combined = run_key(["--bytes", "x", "--uint", "7", "--string", "target=aarch64-macos", "--list", "-O2", "-c"])
    check(combined == EXPECTED[("combined",)], "combined vector")

    with tempfile.TemporaryDirectory() as temp:
        first = os.path.join(temp, "a.txt")
        second = os.path.join(temp, "empty.txt")
        with open(first, "wb") as handle:
            handle.write(b"hello cache\n")
        with open(second, "wb") as handle:
            pass
        p1 = invoke(["content-digest", first])
        p2 = invoke(["content-digest", second])
        check(p1.returncode == 0 and p1.stdout.strip() == EXPECTED[("file", "hello cache\n")], "file vector")
        check(p2.returncode == 0 and p2.stdout.strip() == EXPECTED[("file", "")], "empty file vector")


def test_relocation():
    with tempfile.TemporaryDirectory() as temp:
        source = os.path.join(temp, "source.txt")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("relocate input\n")
        count = os.path.join(temp, "count")
        root1 = os.path.join(temp, "cache")
        root2 = os.path.join(temp, "moved-cache")
        args = ["--file", source, "--write", "out=relocated", "--output", "out", "--count", count]
        digest1, path1 = run_get(root1, args)
        check(read_count(count) == 1, "relocation first build")
        check(os.path.exists(os.path.join(path1, "out")), "relocation output")
        os.rename(root1, root2)
        digest2, path2 = run_get(root2, args)
        check(digest1 == digest2, "relocation digest changed")
        check(read_count(count) == 1, "relocation rebuilt")
        check(os.path.normpath(path2) == os.path.join(root2, "o", digest2), "relocation path: %s" % path2)
        check(os.path.exists(os.path.join(path2, "out")), "relocation output after move")


def test_boundaries_and_paths():
    with tempfile.TemporaryDirectory() as temp:
        directory = os.path.join(temp, "dir with space", "caf\u00e9-\u6587\u4ef6")
        os.makedirs(directory)
        source = os.path.join(directory, "input file.txt")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("unicode path\n")
        count = os.path.join(temp, "count")
        root = os.path.join(temp, "cache")
        base = ["--write", "out=path", "--output", "out", "--count", count]
        digest0, _ = run_get(root, ["--prefixed-file", "0:" + source] + base)
        check(read_count(count) == 1, "prefixed file build")
        digest_again, _ = run_get(root, ["--prefixed-file", "0:" + source] + base)
        check(digest_again == digest0 and read_count(count) == 1, "space/unicode path hit")
        digest1, _ = run_get(root, ["--prefix", "1=" + temp, "--prefixed-file", "1:" + source] + base)
        check(digest1 != digest0 and read_count(count) == 2, "prefix class miss")

        root2 = os.path.join(temp, "cache2")
        count2 = os.path.join(temp, "count2")
        base2 = ["--write", "out=x", "--output", "out", "--count", count2]
        d1, _ = run_get(root2, ["--list", "ab", "c"] + base2)
        d2, _ = run_get(root2, ["--list", "a", "bc"] + base2)
        check(d1 != d2 and read_count(count2) == 2, "argv boundary miss")


def test_prefix_roots():
    with tempfile.TemporaryDirectory() as temp:
        tree = os.path.join(temp, "src")
        os.makedirs(tree)
        source = os.path.join(tree, "input.c")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("int a;\n")
        root = os.path.join(temp, "cache")
        count = os.path.join(temp, "count")
        base = ["--write", "out=obj", "--output", "out", "--count", count]
        args = ["--prefix", "1=" + tree, "--prefixed-file", "1:" + source] + base
        digest1, path1 = run_get(root, args)
        check(read_count(count) == 1, "prefix first build")
        manifests = [name for name in os.listdir(os.path.join(root, "h")) if name != "timestamp"]
        check(len(manifests) == 1, "prefix expected one manifest")
        data = open(os.path.join(root, "h", manifests[0]), "rb").read()
        check(not mentions(data.decode("utf-8", "replace"), tree), "manifest stored absolute prefix root")

        moved = os.path.join(temp, "moved")
        os.rename(tree, moved)
        moved_source = os.path.join(moved, "input.c")
        moved_args = ["--prefix", "1=" + moved, "--prefixed-file", "1:" + moved_source] + base
        digest2, path2 = run_get(root, moved_args)
        check(digest2 == digest1 and read_count(count) == 1, "moved prefix tree did not hit")
        check(path2 == path1, "moved prefix path changed")

        other = os.path.join(temp, "other")
        os.rename(moved, other)
        other_source = os.path.join(other, "input.c")
        digest3, _ = run_get(root, ["--prefix", "2=" + other, "--prefixed-file", "2:" + other_source] + base)
        check(digest3 != digest1 and read_count(count) == 2, "different prefix index did not miss")

        # A discovered header below the prefix follows the moved root.
        dep_tree = os.path.join(temp, "dep-src")
        os.makedirs(dep_tree)
        dep_source = os.path.join(dep_tree, "unit.c")
        header = os.path.join(dep_tree, "header.h")
        with open(dep_source, "w", encoding="utf-8") as handle:
            handle.write("int main(void) { return 0; }\n")
        with open(header, "w", encoding="utf-8") as handle:
            handle.write("int x;\n")
        dep_root = os.path.join(temp, "dep-cache")
        dep_count = os.path.join(temp, "dep-count")
        dep_base = ["--write", "out.o=obj", "--output", "out.o", "--count", dep_count]

        def dep_args(tree_path, header_path):
            return [
                "--prefix", "1=" + tree_path,
                "--prefixed-file", "1:" + os.path.join(tree_path, "unit.c"),
                "--depfile", "dep.d=out.o: " + header_path + "\n",
            ] + dep_base

        d1, _ = run_get(dep_root, dep_args(dep_tree, header))
        check(read_count(dep_count) == 1, "prefixed depfile first build")
        dep_moved = os.path.join(temp, "dep-moved")
        os.rename(dep_tree, dep_moved)
        moved_header = os.path.join(dep_moved, "header.h")
        d2, _ = run_get(dep_root, dep_args(dep_moved, moved_header))
        check(d2 == d1 and read_count(dep_count) == 1, "prefixed depfile did not hit after move")
        with open(moved_header, "w", encoding="utf-8") as handle:
            handle.write("int y;\n")
        d3, _ = run_get(dep_root, dep_args(dep_moved, moved_header))
        check(d3 != d1 and read_count(dep_count) == 2, "edited moved depfile header did not miss")

        outside = os.path.join(temp, "outside.c")
        with open(outside, "w", encoding="utf-8") as handle:
            handle.write("int outside;\n")
        error_root = os.path.join(temp, "error-cache")
        proc = invoke(["get", "--root", error_root, "--prefix", "1=" + other, "--prefixed-file", "1:" + outside] + base)
        check(proc.returncode != 0, "file outside prefix root unexpectedly succeeded")
        combined = proc.stdout + proc.stderr
        check(mentions(combined, outside), "outside error missing file: %s" % combined)
        check("prefix 1" in combined, "outside error missing prefix: %s" % combined)
        check(mentions(combined, other), "outside error missing root: %s" % combined)

        proc = invoke([
            "get", "--root", error_root,
            "--prefix", "1=" + other,
            "--prefix", "1=" + dep_moved,
            "--bytes", "duplicate-prefix",
        ])
        check(proc.returncode != 0, "duplicate prefix root unexpectedly succeeded")
        combined = proc.stdout + proc.stderr
        check(mentions(combined, other) and mentions(combined, dep_moved), "duplicate prefix error missing roots: %s" % combined)


def test_invalidation():
    with tempfile.TemporaryDirectory() as temp:
        source = os.path.join(temp, "src.c")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("int main(void) { return 0; }\n")
        count = os.path.join(temp, "count")
        root = os.path.join(temp, "cache")
        base = [
            "--file", source,
            "--write", "out=one",
            "--output", "out",
            "--count", count,
        ]
        d0, _ = run_get(root, base + ["--string", "flag=1", "--string", "target=x", "--string", "version=1"])
        check(read_count(count) == 1, "invalidation first build")
        d_hit, _ = run_get(root, base + ["--string", "flag=1", "--string", "target=x", "--string", "version=1"])
        check(d_hit == d0 and read_count(count) == 1, "invalidation unchanged hit")
        d_flag, _ = run_get(root, base + ["--string", "flag=2", "--string", "target=x", "--string", "version=1"])
        check(d_flag != d0 and read_count(count) == 2, "changed flag misses")
        d_target, _ = run_get(root, base + ["--string", "flag=2", "--string", "target=y", "--string", "version=1"])
        check(d_target != d_flag and read_count(count) == 3, "changed target misses")
        d_version, _ = run_get(root, base + ["--string", "flag=2", "--string", "target=y", "--string", "version=2"])
        check(d_version != d_target and read_count(count) == 4, "changed version misses")

        # Discovered header through a quoted depfile path with spaces.
        inc_dir = os.path.join(temp, "inc dir")
        os.makedirs(inc_dir)
        header = os.path.join(inc_dir, "header file.h")
        with open(header, "w", encoding="utf-8") as handle:
            handle.write("int a;\n")
        dep_count = os.path.join(temp, "dep-count")
        dep_root = os.path.join(temp, "dep-cache")
        depfile_text = 'out.o: "' + header + '"\n'
        dep_args = [
            "--depfile", "dep.d=" + depfile_text,
            "--write", "out.o=obj",
            "--output", "out.o",
            "--count", dep_count,
        ]
        d1, _ = run_get(dep_root, dep_args)
        check(read_count(dep_count) == 1, "depfile initial build")
        d1_hit, _ = run_get(dep_root, dep_args)
        check(d1_hit == d1 and read_count(dep_count) == 1, "depfile unchanged hit")
        with open(header, "w", encoding="utf-8") as handle:
            handle.write("int b;\n")
        d2, _ = run_get(dep_root, dep_args)
        check(d2 != d1 and read_count(dep_count) == 2, "edited discovered header misses")

        # Touching an input without changing bytes still hits.
        touch_count = os.path.join(temp, "touch-count")
        touch_root = os.path.join(temp, "touch-cache")
        touch_args = [
            "--file", source,
            "--write", "out=touch",
            "--output", "out",
            "--count", touch_count,
        ]
        t1, _ = run_get(touch_root, touch_args)
        check(read_count(touch_count) == 1, "touch initial build")
        stat = os.stat(source)
        os.utime(source, ns=(stat.st_atime_ns + 5_000_000_000, stat.st_mtime_ns + 5_000_000_000))
        t2, _ = run_get(touch_root, touch_args)
        check(t2 == t1 and read_count(touch_count) == 1, "touched unchanged file hit")

        # A recently modified input at/after the cache timestamp has its stat
        # zeroed and is rehashed, detecting a same-size change.
        recent = os.path.join(temp, "recent.c")
        with open(recent, "wb") as handle:
            handle.write(b"AAAA")
        future_ns = time.time_ns() + 3_600_000_000_000
        os.utime(recent, ns=(future_ns, future_ns))
        recent_count = os.path.join(temp, "recent-count")
        recent_root = os.path.join(temp, "recent-cache")
        recent_args = [
            "--file", recent,
            "--write", "out=recent",
            "--output", "out",
            "--count", recent_count,
        ]
        r1, _ = run_get(recent_root, recent_args)
        check(read_count(recent_count) == 1, "recent initial build")
        with open(recent, "wb") as handle:
            handle.write(b"BBBB")
        os.utime(recent, ns=(future_ns, future_ns))
        r2, _ = run_get(recent_root, recent_args)
        check(r2 != r1 and read_count(recent_count) == 2, "recent modified input rehashed")


def test_damage_and_rebuild():
    with tempfile.TemporaryDirectory() as temp:
        count = os.path.join(temp, "count")
        root = os.path.join(temp, "cache")
        args = ["--bytes", "damage", "--write", "out=good-content", "--output", "out", "--count", count]

        def output_path(digest):
            return os.path.join(root, "o", digest, "out")

        digest, path = run_get(root, args)
        check(read_count(count) == 1, "damage initial build")
        check(open(output_path(digest), "rb").read() == b"good-content", "initial output")

        # Damaged manifest: flip one byte in the locked manifest file.
        manifest_dir = os.path.join(root, "h")
        manifests = [name for name in os.listdir(manifest_dir) if name != "timestamp"]
        check(len(manifests) == 1, "expected one manifest")
        manifest_path = os.path.join(manifest_dir, manifests[0])
        data = bytearray(open(manifest_path, "rb").read())
        check(len(data) > 10, "manifest too short")
        data[len(data) // 2] ^= 0x5A
        with open(manifest_path, "wb") as handle:
            handle.write(data)
        d, _ = run_get(root, args)
        check(d == digest and read_count(count) == 2, "damaged manifest rebuild")
        check(open(output_path(digest), "rb").read() == b"good-content", "damaged manifest output")

        os.remove(output_path(digest))
        d, _ = run_get(root, args)
        check(d == digest and read_count(count) == 3, "deleted output rebuild")
        check(open(output_path(digest), "rb").read() == b"good-content", "deleted output restored")

        with open(output_path(digest), "wb") as handle:
            handle.write(b"g")
        d, _ = run_get(root, args)
        check(d == digest and read_count(count) == 4, "truncated output rebuild")
        check(open(output_path(digest), "rb").read() == b"good-content", "truncated output restored")

        with open(output_path(digest), "wb") as handle:
            handle.write(b"bad-content!")
        d, _ = run_get(root, args)
        check(d == digest and read_count(count) == 5, "same-size corrupted output rebuild")
        check(open(output_path(digest), "rb").read() == b"good-content", "corrupted output restored")
        d, _ = run_get(root, args)
        check(d == digest and read_count(count) == 5, "repaired cache hits")


def test_rebuild_keeps_a_current_output():
    with tempfile.TemporaryDirectory() as temp:
        count = os.path.join(temp, "count")
        root = os.path.join(temp, "cache")
        args = ["--bytes", "full", "--count", count, "--many-outputs", "40", "--output-name-length", "100" if WINDOWS else "200"]
        if WINDOWS:
            digest, path = run_get(root, args)
            manifests = [name for name in os.listdir(os.path.join(root, "h")) if name != "timestamp"]
            check(len(manifests) == 1, "expected one manifest")
            os.remove(os.path.join(root, "h", manifests[0]))
        else:
            import resource

            def limit():
                signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
                resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))

            full = subprocess.run(get_args(root, args), capture_output=True, text=True, env=base_env(), timeout=60, preexec_fn=limit)
            check(full.returncode == 0 and "manifest file" in full.stderr, "the manifest was written: %s" % full.stderr)
            digest, path = parse_result(full.stdout)
        before = {name: os.stat(os.path.join(path, name)).st_ino for name in os.listdir(path)}
        check(len(before) == 40, "outputs without a manifest: %d" % len(before))
        check(run_get(root, args) == (digest, path) and read_count(count) == 2, "an output without a manifest was not built again")
        after = {name: os.stat(os.path.join(path, name)).st_ino for name in os.listdir(path)}
        check(after == before, "a build replaced an output that another process may be reading")
        check(os.listdir(os.path.join(root, "tmp")) == [], "temporary directories after a second build")
        check(run_get(root, args) == (digest, path) and read_count(count) == 2, "the second build was not recorded")


def test_races():
    with tempfile.TemporaryDirectory() as temp:
        # Eight processes request one key: exactly one builder runs.
        count = os.path.join(temp, "race-count")
        root = os.path.join(temp, "race-cache")
        args = [
            "get", "--root", root,
            "--bytes", "race-key",
            "--write", "out=race",
            "--output", "out",
            "--count", count,
            "--sleep-ms", "300",
        ]
        procs = [subprocess.Popen([CACHE_TEST] + args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", env=base_env()) for _ in range(8)]
        results = []
        for proc in procs:
            stdout, stderr = proc.communicate(timeout=30)
            check(proc.returncode == 0, "race process failed: %s" % stderr)
            results.append(parse_result(stdout))
        check(len({digest for digest, _ in results}) == 1, "race digests differ")
        check(read_count(count) == 1, "race ran builder %d times" % read_count(count))

        # Warm readers do not block each other while the first holds its entry.
        warm_count = os.path.join(temp, "reader-count")
        warm_root = os.path.join(temp, "reader-cache")
        warm_args = [
            "--bytes", "reader-key",
            "--write", "out=warm",
            "--output", "out",
            "--count", warm_count,
        ]
        run_get(warm_root, warm_args)
        check(read_count(warm_count) == 1, "warm build")
        holder_args = ["get", "--root", warm_root, "--hold-ms", "1500"] + warm_args
        holder = subprocess.Popen([CACHE_TEST] + holder_args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", env=base_env())
        try:
            line = holder.stdout.readline()
            check(line.startswith("digest "), "holder did not publish result: %r" % line)
            started = time.monotonic()
            reader = invoke(["get", "--root", warm_root] + warm_args, timeout=5)
            elapsed = time.monotonic() - started
            check(reader.returncode == 0, "reader failed: %s" % reader.stderr)
            check(elapsed < 1.0, "warm reader blocked for %.3fs" % elapsed)
            check(holder.poll() is None, "holder exited before overlap check")
        finally:
            stdout, stderr = holder.communicate(timeout=10)
            check(holder.returncode == 0, "holder failed: %s" % stderr)
        check(read_count(warm_count) == 1, "warm readers rebuilt")

        # Writer killed before rename.
        kill_count = os.path.join(temp, "kill-count")
        kill_root = os.path.join(temp, "kill-cache")
        kill_args = [
            "get", "--root", kill_root,
            "--bytes", "kill-before",
            "--write", "out=repaired",
            "--output", "out",
            "--count", kill_count,
            "--sleep-ms", "5000",
        ]
        writer = subprocess.Popen([CACHE_TEST] + kill_args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", env=base_env())
        deadline = time.monotonic() + 10
        while read_count(kill_count) == 0 and time.monotonic() < deadline:
            time.sleep(0.01)
        check(read_count(kill_count) == 1, "before-rename writer never started builder")
        writer.kill()
        writer.wait(timeout=10)
        repair_args = [
            "--bytes", "kill-before",
            "--write", "out=repaired",
            "--output", "out",
            "--count", kill_count,
        ]
        started = time.monotonic()
        digest, path = run_get(kill_root, repair_args, timeout=30)
        check(time.monotonic() - started < 30, "before-rename repair timed out")
        check(read_count(kill_count) == 2, "before-rename repair did not rebuild")
        check(open(os.path.join(path, "out"), "rb").read() == b"repaired", "before-rename output")

        # Writer killed after the rename, before the manifest is complete.
        key_root = os.path.join(temp, "key-cache")
        key_digest = run_key(["--bytes", "kill-after"])
        after_count = os.path.join(temp, "after-count")
        after_root = os.path.join(temp, "after-cache")
        output_dir = os.path.join(after_root, "o", key_digest)
        many_outputs = 5000 if WINDOWS else 30000
        after_write_args = [
            "get", "--root", after_root,
            "--bytes", "kill-after",
            "--count", after_count,
            "--many-outputs", str(many_outputs),
            "--output-name-length", "100" if WINDOWS else "220",
        ]
        last_output = b"f%05d" % (many_outputs - 1)

        # A busy machine can kill the writer so late that its manifest is already whole.
        def manifest_is_whole():
            manifests = os.path.join(after_root, "h")
            return any(last_output in open(os.path.join(manifests, name), "rb").read() for name in os.listdir(manifests))

        killed_after = False
        for attempt in range(5):
            shutil.rmtree(after_root, ignore_errors=True)
            if os.path.exists(after_count):
                os.remove(after_count)
            writer = subprocess.Popen([CACHE_TEST] + after_write_args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", env=base_env())
            while writer.poll() is None and not os.path.exists(output_dir):
                pass
            if writer.poll() is None:
                writer.kill()
                writer.wait(timeout=10)
                if manifest_is_whole():
                    continue
                killed_after = True
                break
            writer.wait(timeout=10)
        check(killed_after, "could not kill writer between rename and manifest write")
        started = time.monotonic()
        repair_after_args = [
            "--bytes", "kill-after",
            "--write", "out=repaired-after",
            "--output", "out",
            "--count", after_count,
        ]
        digest, path = run_get(after_root, repair_after_args, timeout=120)
        check(time.monotonic() - started < 120, "after-rename repair timed out")
        check(read_count(after_count) >= 2, "after-rename repair did not rebuild")
        check(digest == key_digest, "after-rename digest changed")
        check(open(os.path.join(path, "out"), "rb").read() == b"repaired-after", "after-rename output")
        hit_d, _ = run_get(after_root, repair_after_args, timeout=30)
        check(hit_d == key_digest and read_count(after_count) >= 2, "after-rename repaired cache hits")


def test_unwritable_root():
    with tempfile.TemporaryDirectory() as temp:
        locked = os.path.join(temp, "locked")
        if WINDOWS:
            open(locked, "wb").close()
        else:
            os.mkdir(locked)
            os.chmod(locked, 0o555)
        cache_root = os.path.join(locked, "tonic-cache")
        count = os.path.join(temp, "count")
        try:
            proc = invoke(
                ["get", "--bytes", "unwritable", "--write", "out=no", "--output", "out", "--count", count],
                env={"TONIC_GLOBAL_CACHE_DIR": cache_root},
                timeout=30,
            )
        finally:
            os.chmod(locked, 0o755)
        check(proc.returncode != 0, "unwritable root unexpectedly succeeded")
        combined = (proc.stdout + proc.stderr).lower()
        check("create directory" in combined, "unwritable error missing operation: %s" % combined)
        check(mentions(combined, cache_root.lower()), "unwritable error missing path: %s" % combined)
        check("tonic_global_cache_dir" in combined, "unwritable error missing variable: %s" % combined)
        check(not os.path.exists(count), "unwritable root built something")

        env = base_env()
        env.pop("HOME", None)
        env.pop("XDG_CACHE_HOME", None)
        env.pop("LOCALAPPDATA", None)
        proc = subprocess.run(
            [CACHE_TEST, "get", "--bytes", "missing-base", "--write", "out=no", "--output", "out"],
            capture_output=True,
            encoding="utf-8",
            env=env,
            timeout=30,
        )
        check(proc.returncode != 0, "missing base unexpectedly succeeded")
        combined = (proc.stdout + proc.stderr).lower()
        check("home" in combined or "localappdata" in combined, "missing base did not name variable: %s" % combined)


def age(path, days):
    moment = time.time() - days * 86400
    os.utime(path, (moment, moment))


def make_writable(root, writable):
    if WINDOWS:
        everyone = "*S-1-1-0"
        rule = ["/remove:d", everyone] if writable else ["/deny", everyone + ":(OI)(CI)(WD,AD,WEA,WA,DC,DE)"]
        subprocess.run(["icacls", root, *rule], check=True, stdout=subprocess.DEVNULL)
        return
    for directory, _, names in os.walk(root):
        os.chmod(directory, 0o755 if writable else 0o555)
        for name in names:
            os.chmod(os.path.join(directory, name), 0o644 if writable else 0o444)


def can_write(directory):
    probe = os.path.join(directory, "probe")
    try:
        open(probe, "xb").close()
    except OSError:
        return False
    os.remove(probe)
    return True


def test_read_only_cache():
    with tempfile.TemporaryDirectory() as temp:
        root = os.path.join(temp, "cache")
        count = os.path.join(temp, "count")
        source = os.path.join(temp, "source.c")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("one\n")
        args = ["--file", source, "--write", "out=read-only", "--output", "out", "--count", count]
        digest, _ = run_get(root, args)
        shutil.rmtree(os.path.join(root, "tmp"))
        make_writable(root, False)
        try:
            check(run_get(root, args)[0] == digest and read_count(count) == 1, "read-only hit")
            if can_write(os.path.join(root, "h")):
                check(not WINDOWS, "this folder still takes new files")
                return
            readers = [
                subprocess.Popen(
                    get_args(root, args + ["--hold-ms", "300"]),
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", env=base_env(),
                )
                for _ in range(4)
            ]
            for reader in readers:
                stdout, stderr = reader.communicate(timeout=30)
                check(reader.returncode == 0 and parse_result(stdout)[0] == digest, "read-only readers: %s" % stderr)
            with open(source, "w", encoding="utf-8") as handle:
                handle.write("two\n")
            for extra in (args, ["--bytes", "absent"] + args):
                proc = invoke(["get", "--root", root] + extra)
                check(proc.returncode == 1, "read-only miss succeeded")
                check(mentions(proc.stderr, os.path.join(root, "h")) and "for writing" in proc.stderr,
                      "read-only miss error: %s" % proc.stderr)
            check(read_count(count) == 1, "read-only miss ran the builder")
        finally:
            make_writable(root, True)


def test_pruning():
    with tempfile.TemporaryDirectory() as temp:
        root = os.path.join(temp, "cache")
        count = os.path.join(temp, "count")
        base = ["--write", "out=pruned", "--output", "out", "--count", count]
        source = os.path.join(temp, "source.c")

        def write_source(text):
            with open(source, "w", encoding="utf-8") as handle:
                handle.write(text)

        def manifests():
            return sorted(name for name in os.listdir(os.path.join(root, "h")) if name != "timestamp")

        def outputs():
            return sorted(os.listdir(os.path.join(root, "o")))

        def age_everything(days):
            for folder in ("h", "o", "tmp"):
                for name in os.listdir(os.path.join(root, folder)):
                    age(os.path.join(root, folder, name), days)

        used = ["--bytes", "used"] + base
        replaced = ["--file", source] + base
        used_digest, _ = run_get(root, used)
        used_manifest = manifests()
        write_source("one\n")
        first, _ = run_get(root, replaced)
        write_source("two\n")
        second, _ = run_get(root, replaced)
        check(first != second and set(outputs()) == {used_digest, first, second}, "outputs before pruning")

        stamp = os.path.join(root, "prune.timestamp")
        age_everything(30)
        age(stamp, 8)
        run_get(root, ["--bytes", "other"] + base)
        check({used_digest, first, second} <= set(outputs()), "pruned an entry unused for only 30 days")
        check(time.time() - os.stat(stamp).st_mtime < 3600, "pruning time not refreshed")

        age_everything(32)
        run_get(root, used)
        check(set(outputs()) >= {first, second}, "pruned again before a week had passed")
        age(stamp, 8)
        locked_names = [name for name in manifests() if name not in used_manifest]
        before = outputs()
        locked = [open_removable(os.path.join(root, "h", name)) for name in locked_names]
        for handle in locked:
            lock(handle)
        run_get(root, used)
        for handle in locked:
            lock(handle, False)
            handle.close()
        check(set(locked_names) <= set(manifests()), "pruned a locked manifest")
        check(outputs() == before, "pruned the output of a locked manifest")
        age(stamp, 8)
        run_get(root, used)
        check(manifests() == used_manifest, "manifests after pruning: %s" % manifests())
        check(outputs() == [used_digest], "outputs after pruning: %s" % outputs())
        check(os.listdir(os.path.join(root, "tmp")) == [], "temporary directories after pruning")
        builds = read_count(count)
        check(run_get(root, used)[0] == used_digest and read_count(count) == builds, "used entry rebuilt")
        check(run_get(root, replaced)[0] == second and read_count(count) == builds + 1, "pruned entry not rebuilt")


def test_runtimes_are_not_pruned():
    for name in ("libruntime.dylib", "runtime.dll"):
        with tempfile.TemporaryDirectory() as temp:
            root = os.path.join(temp, "cache")
            source = os.path.join(temp, "source.c")
            runtime = ["--file", source, "--write", name + "=runtime", "--output", name]
            kept = []
            for text in ("one\n", "two\n"):
                with open(source, "w", encoding="utf-8") as handle:
                    handle.write(text)
                kept.append(run_get(root, runtime)[1])
            for folder in ("h", "o"):
                for entry in os.listdir(os.path.join(root, folder)):
                    age(os.path.join(root, folder, entry), 400)
            age(os.path.join(root, "prune.timestamp"), 8)
            run_get(root, ["--bytes", "other", "--write", "out=other", "--output", "out"])
            check(all(os.path.isfile(os.path.join(path, name)) for path in kept), "pruned %s, which a program loads" % name)


def test_pruning_time():
    with tempfile.TemporaryDirectory() as temp:
        root = os.path.join(temp, "cache")
        outputs = os.path.join(root, "o")
        stamp = os.path.join(root, "prune.timestamp")
        other = ["--bytes", "other", "--write", "out=other", "--output", "out"]
        run_get(root, other)

        def add_orphans():
            for index in range(300):
                path = os.path.join(outputs, "%032x" % index)
                os.mkdir(path)
                age(path, 32)

        add_orphans()
        age(stamp, 8)
        run_get(root, other)
        check(len(os.listdir(outputs)) == 1, "old outputs without a manifest were kept")
        check(os.stat(stamp).st_mtime_ns >= os.stat(outputs).st_mtime_ns, "the pruning time was written before the pruning")
        add_orphans()
        age(stamp, -30)
        run_get(root, other)
        check(len(os.listdir(outputs)) == 1, "a pruning time in the future stops the pruning")
        check(abs(time.time() - os.stat(stamp).st_mtime) < 3600, "a pruning time in the future was kept")
        if os.name == "posix" and os.getuid() != 0:
            add_orphans()
            age(stamp, 8)
            os.chmod(os.path.join(root, "h"), 0o300)
            run_get(root, other)
            os.chmod(os.path.join(root, "h"), 0o700)
            check(len(os.listdir(outputs)) == 301, "pruned outputs although the manifests could not be listed")


def test_new_times_are_recorded():
    with tempfile.TemporaryDirectory() as temp:
        root = os.path.join(temp, "cache")
        count = os.path.join(temp, "count")
        source = os.path.join(temp, "source.c")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("source\n")
        age(source, 2)
        args = ["--file", source, "--write", "out=times", "--output", "out", "--count", count]
        first, _ = run_get(root, args)
        directory = os.path.join(root, "h")
        manifest = os.path.join(directory, [name for name in os.listdir(directory) if name != "timestamp"][0])

        def contents():
            with open(manifest, "rb") as handle:
                return handle.read()

        built = contents()
        age(source, 1)
        check(run_get(root, args)[0] == first and read_count(count) == 1, "touched input rebuilt")
        touched = contents()
        check(touched != built, "the new time of an unchanged input was not recorded")
        check(run_get(root, args)[0] == first and contents() == touched, "an unchanged input was recorded again")


def test_manifest_replaced_while_waiting():
    with tempfile.TemporaryDirectory() as temp:
        root = os.path.join(temp, "cache")
        count = os.path.join(temp, "count")
        args = ["--bytes", "replaced", "--write", "out=x", "--output", "out", "--count", count]
        run_get(root, args)
        directory = os.path.join(root, "h")
        manifest = os.path.join(directory, [name for name in os.listdir(directory) if name != "timestamp"][0])
        with open_removable(manifest) as held:
            lock(held)
            waiter = subprocess.Popen(
                get_args(root, args), stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", env=base_env())
            time.sleep(0.5)
            check(waiter.poll() is None, "waiter did not wait")
            os.remove(manifest)
            lock(held, False)
        stdout, stderr = waiter.communicate(timeout=30)
        check(waiter.returncode == 0, "waiter failed: %s" % stderr)
        check(read_count(count) == 2, "waiter used a removed manifest")
        check(os.path.getsize(manifest) > 0, "waiter wrote a removed manifest")


TESTS = [
    test_fixed_vectors,
    test_relocation,
    test_boundaries_and_paths,
    test_prefix_roots,
    test_invalidation,
    test_damage_and_rebuild,
    test_rebuild_keeps_a_current_output,
    test_races,
    test_unwritable_root,
    test_read_only_cache,
    test_pruning,
    test_runtimes_are_not_pruned,
    test_pruning_time,
    test_new_times_are_recorded,
    test_manifest_replaced_while_waiting,
]


def main():
    if not CACHE_TEST or not os.path.exists(CACHE_TEST):
        print("usage: python3 -B tests/cache.py <path to cache-test>", file=sys.stderr)
        return 2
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
