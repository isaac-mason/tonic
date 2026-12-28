#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 <tonic>" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")

case "$host_os" in
    macos)
        ;;
    linux)
        root=
        if [ "$(id -u)" != 0 ]; then
            root='sudo -n'
            if ! sudo -n true 2> /dev/null; then
                echo "small-disk: SKIPPED on linux: mounting a small tmpfs needs root or sudo without a password"
                exit 0
            fi
        fi
        ;;
    *)
        echo "small-disk: SKIPPED on $host_os: this test only knows how to make a small disk on linux and macos"
        exit 0
        ;;
esac

python=$(command -v python3 || command -v python)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/tonic-small-disk.XXXXXX")
scratch=$(cd "$scratch" && pwd)
disk=$scratch/disk
mounted=0
cleanup() {
    if [ "$mounted" = 1 ]; then
        if [ "$host_os" = macos ]; then
            attempt=1
            # The folder may be busy for a moment or unmounted already, so only the device tells whether the disk is gone.
            until { umount -f "$disk" >> "$scratch/detach.log" 2>&1 || true; } && hdiutil detach -force "$device" >> "$scratch/detach.log" 2>&1 || [ ! -e "$device" ]; do
                if [ "$attempt" = 10 ]; then
                    echo "small-disk: the disk did not detach: $(cat "$scratch/detach.log")" >&2
                    exit 1
                fi
                attempt=$((attempt + 1))
                sleep 1
            done
        else
            $root umount "$disk"
        fi
    fi
    rm -rf "$scratch"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir "$disk"
cd "$scratch"

if [ "$host_os" = macos ]; then
    # In memory, since a disk image in a file waits for minutes when the machine's own disk is slow.
    hdiutil attach -nomount ram://24576 > attach.log
    device=$(awk 'NR == 1 { print $1 }' attach.log)
    mounted=1
    newfs_hfs -v tonic-small-disk "$device" > format.log
    mount -t hfs -o nobrowse "$device" "$disk"
else
    $root mount -t tmpfs -o size=12m,mode=1777 tmpfs "$disk"
    mounted=1
fi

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
cat > puts.c <<'EOF'
int puts(const char *);
void _start(void) {
    puts("x");
    for (;;) {}
}
EOF
printf '1 RCDATA { "a resource" }\n' > resource.rc
cat > exit.c <<'EOF'
int __stdcall ExitProcess(unsigned);
void mainCRTStartup(void) { ExitProcess(3); }
EOF

"$python" -B - "$tonic" "$disk" <<'EOF'
import errno
import os
import pathlib
import shutil
import signal
import subprocess
import sys

tonic, disk = sys.argv[1], pathlib.Path(sys.argv[2])
cache, filler = disk / "cache", disk / "filler"
LIMIT = 120
CASES = {
    "start_file": (range(0, 65, 8), ["-target", "x86_64-linux-musl", "-nodefaultlibs", "start.c", "-o", "start"]),
    "compiler_rt": ((0, 700, 1400, 3000), ["-target", "x86_64-linux-none", "divide.c", "-o", "divide"]),
    "import_library": ((*range(0, 65, 4), 512), ["-target", "x86_64-windows-gnu", "-nostdlib", "exit.c", "-lkernel32", "-o", "exit.exe"]),
    "glibc_stubs": ((*range(0, 751, 50), 3000), ["-target", "aarch64-linux-gnu", "-nostdlib", "puts.c", "-lc", "-o", "puts"]),
}


def processes(process):
    listed = subprocess.run(["ps", "-A", "-o", "pid=,ppid=,stat=,etime=,command="], stdout=subprocess.PIPE, encoding="utf-8", errors="replace", timeout=30).stdout
    family, lines = [str(process)], []
    for line in sorted(listed.splitlines(), key=lambda line: int(line.split()[0])):
        pid, parent = line.split()[:2]
        if pid in family or parent in family:
            family.append(pid)
            lines.append(line[:400])
    if shutil.which("sample"):
        for pid in dict.fromkeys(family):
            lines.append(subprocess.run(["sample", pid, "1"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace", timeout=30).stdout[:4000])
    return "\n".join(lines)


def link(folder, arguments):
    output = pathlib.Path(arguments[-1])
    output.unlink(missing_ok=True)
    process = subprocess.Popen([tonic, "cc", *arguments], env=dict(os.environ, TONIC_GLOBAL_CACHE_DIR=str(folder)),
                               stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
    try:
        text, _ = process.communicate(timeout=LIMIT)
    except subprocess.TimeoutExpired:
        try:
            print(processes(process.pid), file=sys.stderr)
        except subprocess.TimeoutExpired as error:
            print(f"small-disk: {error}", file=sys.stderr)
        # The compiles that it started would go on writing to the disk of the next case.
        os.killpg(process.pid, signal.SIGKILL)
        process.wait()
        return None, f"still running after {LIMIT} s", None
    contents = output.read_bytes() if output.exists() else None
    return process.returncode, text.decode(errors="replace"), contents


def fill(free):
    size = 0
    with open(filler, "wb", buffering=0) as file:
        for block in (65536, 4096):
            try:
                while True:
                    size += file.write(b"\1" * block)
            except OSError as error:
                if error.errno != errno.ENOSPC:
                    raise
        os.fsync(file.fileno())
        file.truncate(max(size - free * 1024, 0))
        os.fsync(file.fileno())


def faults(arguments, expected, free):
    shutil.rmtree(cache, ignore_errors=True)
    filler.unlink(missing_ok=True)
    fill(free)
    code, text, contents = link(cache, arguments)
    left = [path.name for path in (cache / "tmp").glob("tmp-*")]
    found = []
    if code == 0:
        if contents != expected:
            found.append("made another program")
    else:
        for part in ("No space left on device", str(cache)):
            if part not in text:
                found.append(f"does not name {part}")
        for part in ("LLVM ERROR", "PLEASE submit", "Stack dump", ".def.in"):
            if part in text:
                found.append(f"says {part}")
    if left:
        found.append(f"left {' '.join(left)}")
    filler.unlink()
    again, later, contents = link(cache, arguments)
    if again != 0 or contents != expected:
        found.append(f"the next link with space again: exit {again}, {'another' if contents else 'no'} program\n{later}")
    return code, text, found


failed = []
for name, (levels, arguments) in CASES.items():
    code, text, expected = link(pathlib.Path("clean-" + name).absolute(), arguments)
    if code != 0 or not expected:
        sys.exit(f"small-disk: {name}: a link with enough space: exit {code}\n{text}")
    codes = []
    for free in levels:
        code, text, found = faults(arguments, expected, free)
        codes.append(code)
        if found:
            failed.append(name)
            print(f"small-disk: {name} with {free} KB free: exit {code}: {'; '.join(found)}\n{text[:1500]}", file=sys.stderr)
    if 0 not in codes or not any(codes):
        failed.append(name)
        print(f"small-disk: {name}: the free space tried does not reach both a full disk and a finished link", file=sys.stderr)
    print(f"small-disk: {name}: {len(codes)} links, {sum(code != 0 for code in codes)} with the disk full", flush=True)
shutil.rmtree(cache, ignore_errors=True)
fragments = disk / "fragments"
fragments.mkdir()
for name, option, target in (("combined_database", "-MJ", disk / "database.json"),
                             ("database_fragments", "-gen-cdb-fragment-path", fragments)):
    if option == "-MJ":
        target.write_bytes(b"")
    fill(0)
    code, text, _ = link(pathlib.Path("clean-start_file").absolute(),
                         ["-target", "x86_64-linux-musl", "-c", "start.c", option, str(target), "-o", "start.o"])
    if code == 0 or str(target) not in text or "No space left on device" not in text or "LLVM ERROR" in text:
        failed.append(name)
        print(f"small-disk: {name} with a full disk: exit {code}\n{text[:1500]}", file=sys.stderr)
    filler.unlink()
    print(f"small-disk: {name}: 1 compile", flush=True)
messages = disk / "messages"
messages.write_bytes(b"")
fill(0)
for name, source, expected in (("lost_error", "int main(void) { return missing; }\n", 1), ("lost_warning", "#warning lost\n", 0)):
    pathlib.Path("message.c").write_text(source)
    with open(messages, "ab") as stderr:
        code = subprocess.run([tonic, "cc", "-target", "x86_64-linux-musl", "-c", "message.c", "-o", "message.o"],
                              stdin=subprocess.DEVNULL, stderr=stderr, timeout=LIMIT).returncode
    if code != expected:
        failed.append(name)
        print(f"small-disk: {name}: exit {code}, expected {expected}", file=sys.stderr)
    print(f"small-disk: {name}: 1 compile", flush=True)
filler.unlink()
for name, options, output in (("resource_file", [], disk / "resource.res"),
                              ("resource_object", ["/:output-format", "coff"], disk / "resource.obj"),
                              ("resource_text", ["/p"], disk / "resource.rcpp"),
                              ("resource_help", ["/?"], None)):
    command = [tonic, "rc", *options]
    if name != "resource_help":
        command += ["/fo", str(output), "--", "resource.rc"]
    results = []
    for full in (True, False):
        for file in filter(None, (output, disk / "stdout")):
            file.write_bytes(b"")
        if full:
            fill(0)
        with open(disk / "stdout", "ab") as stdout:
            results.append(subprocess.run(command, stdin=subprocess.DEVNULL, stdout=stdout, stderr=subprocess.PIPE, timeout=LIMIT))
        if full:
            left = output is not None and name != "resource_text" and output.exists()
            filler.unlink()
    text = results[0].stderr.decode(errors="replace")
    if (results[0].returncode == 0 or left
            or f"unable to write output file '{output or '<stdout>'}': NoSpaceLeft" not in text):
        failed.append(name)
        print(f"small-disk: {name} with a full disk: exit {results[0].returncode}{', left its output' if left else ''}\n{text[:1500]}", file=sys.stderr)
    if results[1].returncode != 0 or not (output or disk / "stdout").stat().st_size:
        failed.append(name)
        print(f"small-disk: {name} with enough space: exit {results[1].returncode}\n{results[1].stderr.decode(errors='replace')[:1500]}", file=sys.stderr)
    print(f"small-disk: {name}: 2 runs", flush=True)
if failed:
    sys.exit(f"small-disk: failed {', '.join(dict.fromkeys(failed))}")
print("small-disk: PASS")
EOF
