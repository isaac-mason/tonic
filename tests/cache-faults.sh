#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <tonic>" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
python=$(command -v python3 || command -v python)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/tonic-cache-faults.XXXXXX")
scratch=$(cd "$scratch" && pwd)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM
cd "$scratch"

cat > start.c <<'EOF'
int main(void) { return 0; }
int __libc_start_main(void) { return 0; }
void _init(void) {}
void _fini(void) {}
EOF
cat > divide.c <<'EOF'
volatile unsigned __int128 value = 9;
void _start(void) {
    value = value / value;
    for (;;) {}
}
EOF

"$python" -B - "$tonic" "$host_os" <<'EOF'
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

tonic, host = sys.argv[1:]
SMALL = ["-target", "x86_64-linux-musl", "-nodefaultlibs", "start.c"]
LARGE = ["-target", "x86_64-linux-none", "divide.c"]
LIMIT = 120
failures = []


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def environment(cache):
    return dict(os.environ, TONIC_GLOBAL_CACHE_DIR=str(cache), TONIC_CACHE_TRACE="1")


def start(cache, program, output):
    output = pathlib.Path(output)
    output.unlink(missing_ok=True)
    return subprocess.Popen([tonic, "cc", *program, "-o", str(output)], env=environment(cache), stdin=subprocess.DEVNULL,
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, errors="replace")


def finish(process, label):
    try:
        return process.communicate(timeout=LIMIT)[1]
    except subprocess.TimeoutExpired:
        process.kill()
        raise AssertionError(f"{label}: still running after {LIMIT} s")


def link(cache, program, output, label):
    process = start(cache, program, output)
    text = finish(process, label)
    require(process.returncode == 0, f"{label}: exit {process.returncode}\n{text}")
    return pathlib.Path(output).read_bytes(), re.findall(r"^[0-9a-f]{32} (hit|build) ", text, re.M)


def fresh(name):
    cache = pathlib.Path(name).absolute()
    shutil.rmtree(cache, ignore_errors=True)
    return cache


def manifests(cache):
    folder = cache / "h"
    return [path for path in folder.iterdir() if path.name != "timestamp"] if folder.is_dir() else []


def outputs(cache):
    folder = cache / "o"
    return list(folder.iterdir()) if folder.is_dir() else []


def building(cache):
    folder = cache / "tmp"
    return [path for path in folder.iterdir() if any(path.glob("obj/*.o"))] if folder.is_dir() else []


def wait_for(condition, process, label):
    deadline = time.monotonic() + LIMIT
    while not condition():
        require(process.poll() is None, f"{label}: the build ended first")
        require(time.monotonic() < deadline, f"{label}: nothing happened in {LIMIT} s")


def recovers(cache, program, expected, label, actions=("build",)):
    contents, taken = link(cache, program, "recovered", label)
    require(contents == expected, f"{label}: the next link made another program")
    require(tuple(taken) in (actions, ("build",)), f"{label}: the next link took {taken}")
    contents, taken = link(cache, program, "again", label)
    require(contents == expected and taken == ["hit"], f"{label}: the piece was not kept, {taken}")


def killed_while_building(small, large):
    cache = fresh("building")
    process = start(cache, LARGE, "killed")
    wait_for(lambda: building(cache), process, "killed while building")
    process.kill()
    finish(process, "killed while building")
    require(not outputs(cache), "a killed build left a finished piece")
    recovers(cache, LARGE, large, "killed while building")


def killed_while_putting_in_place(small, large):
    cache = fresh("placing")
    link(cache, SMALL, "warm", "a cold link")
    piece = str(outputs(cache)[0])
    for _ in range(200):
        fresh("placing")
        process = start(cache, SMALL, "killed")
        while not os.path.exists(piece) and process.poll() is None:
            pass
        process.kill()
        finish(process, "killed while putting in place")
        if os.path.exists(piece) and any(not path.stat().st_size for path in manifests(cache)):
            recovers(cache, SMALL, small, "killed while putting in place")
            return None
    return "tonic was never caught between the two steps in 200 attempts"


def killed_at_any_moment(small, large):
    cache = fresh("moments")
    began = time.monotonic()
    link(cache, SMALL, "warm", "a cold link")
    length = time.monotonic() - began
    for step in range(20):
        fresh("moments")
        process = start(cache, SMALL, "killed")
        time.sleep(length * step / 16)
        process.kill()
        finish(process, "killed at any moment")
        recovers(cache, SMALL, small, f"killed after {step}/16 of a link", ("hit",))


def killed_while_others_wait(small, large):
    cache = fresh("waiting")
    builder = start(cache, LARGE, "killed")
    wait_for(lambda: building(cache), builder, "killed while others wait")
    waiters = [start(cache, LARGE, f"waiter-{index}") for index in range(3)]
    time.sleep(0.3)
    require(builder.poll() is None, "the build ended before it was killed")
    require(len(list((cache / "tmp").iterdir())) == 1, "two processes build one piece at once")
    builder.kill()
    finish(builder, "killed while others wait")
    taken = []
    for index, waiter in enumerate(waiters):
        text = finish(waiter, f"waiter {index}")
        require(waiter.returncode == 0, f"waiter {index}: exit {waiter.returncode}\n{text}")
        require(pathlib.Path(f"waiter-{index}").read_bytes() == large, f"waiter {index} made another program")
        taken += re.findall(r"^[0-9a-f]{32} (hit|build) ", text, re.M)
    require(sorted(taken) == ["build", "hit", "hit"], f"the waiting links took {taken}")


def damage(path, change):
    contents = bytearray(path.read_bytes())
    path.write_bytes(change(contents))


def flipped(position):
    def change(contents):
        contents[int(position * (len(contents) - 1))] ^= 0x5A
        return contents
    return change


CHANGES = {
    "empty": lambda contents: b"",
    "cut to half": lambda contents: contents[:len(contents) // 2],
    "cut by one byte": lambda contents: contents[:-1],
    "with another first byte": flipped(0),
    "with another middle byte": flipped(0.5),
    "with another last byte": flipped(1),
}


def damaged(name, program, expected, find, changes=CHANGES):
    cache = fresh(name)
    link(cache, program, "warm", "a cold link")
    for label, change in changes.items():
        damage(find(cache), change)
        recovers(cache, program, expected, f"{name} {label}")


def damaged_piece(small, large):
    damaged("object", SMALL, small, lambda cache: outputs(cache)[0] / "crt1.o")
    damaged("archive", LARGE, large, lambda cache: outputs(cache)[0] / "libcompiler_rt.a",
            {"cut to half": CHANGES["cut to half"]})


def damaged_manifest(small, large):
    damaged("manifest", SMALL, small, lambda cache: manifests(cache)[0])


def icacls(*arguments):
    result = subprocess.run(["icacls", *arguments], capture_output=True, text=True, errors="replace")
    require(result.returncode == 0, f"icacls {' '.join(arguments)}: {result.stdout}{result.stderr}")


def read_only_on_windows(small, large):
    if host != "windows":
        return "cache-use.sh covers it here"
    cache = fresh("denied")
    link(cache, SMALL, "warm", "a cold link")
    icacls(str(cache), "/deny", "*S-1-1-0:(OI)(CI)(WD,AD,WEA,WA,DE,DC)")
    try:
        refused = False
        try:
            (cache / "h" / "probe").write_bytes(b"")
        except PermissionError:
            refused = True
        require(refused, "the cache can still be written")
        contents, taken = link(cache, SMALL, "denied-hit", "a complete read-only cache")
        require(contents == small and taken == ["hit"], f"a complete read-only cache: {taken}")
        process = start(cache, LARGE, "denied-miss")
        text = finish(process, "an incomplete read-only cache")
        require(process.returncode != 0, "an incomplete read-only cache linked")
        for part in ("libcompiler_rt.a", "for writing", "TONIC_GLOBAL_CACHE_DIR"):
            require(part in text, f"the read-only error does not name {part}:\n{text}")
    finally:
        icacls(str(cache), "/remove:d", "*S-1-1-0")


CASES = (killed_while_building, killed_while_putting_in_place, killed_at_any_moment, killed_while_others_wait,
         damaged_piece, damaged_manifest, read_only_on_windows)
small, _ = link(fresh("small"), SMALL, "small.out", "a cold link")
large, _ = link(fresh("large"), LARGE, "large.out", "a cold link")
for case in CASES:
    began = time.monotonic()
    try:
        skipped = case(small, large)
        ending = f"SKIPPED on {host}: {skipped}" if skipped else f"done in {time.monotonic() - began:.1f} s"
        print(f"cache-faults: {case.__name__} {ending}", flush=True)
    except (AssertionError, OSError) as error:
        failures.append(case.__name__)
        print(f"cache-faults: {case.__name__} FAILED: {error}", file=sys.stderr, flush=True)
if failures:
    sys.exit(f"cache-faults: failed {', '.join(failures)}")
print("cache-faults: PASS")
EOF
