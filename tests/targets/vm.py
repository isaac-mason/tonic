import functools
import http.server
import os
import re
import select
import shutil
import subprocess
import tarfile
import threading
import time
from pathlib import Path

PASSWORD = "targets"
FIRMWARE = {"aarch64": "/usr/share/qemu-efi-aarch64/QEMU_EFI.fd", "riscv64": "/usr/lib/u-boot/qemu-riscv64_smode/u-boot.bin"}
SCRIPT = """cd /tmp/targets
while read row program; do
    cd "$row"
    case $program in
    *-shared) ./"$program" > "$program.out" 2>&1 ;;
    *) LD_LIBRARY_PATH=. LD_32_LIBRARY_PATH=. ./"$program" > "$program.out" 2>&1 ;;
    esac
    status=$?
    echo "@@begin $row $program $status"
    cat "$program.out"
    echo "@@end"
    cd ..
done < programs
echo "@@do""ne"
"""


class Error(Exception):
    pass


class Console:
    def __init__(self, command, log):
        self.log = open(log, "ab")
        self.seen = b""
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def expect(self, pattern, seconds):
        deadline = time.monotonic() + seconds
        compiled = re.compile(pattern.encode())
        while True:
            found = compiled.search(self.seen)
            if found:
                before, self.seen = self.seen[:found.end()], self.seen[found.end():]
                return before
            left = deadline - time.monotonic()
            if left <= 0:
                raise Error(f"no '{pattern}' on the console in {seconds} seconds")
            if select.select([self.process.stdout], [], [], left)[0]:
                block = os.read(self.process.stdout.fileno(), 65536)
                if not block:
                    raise Error(f"the machine stopped before '{pattern}'")
                self.log.write(block)
                self.log.flush()
                self.seen += block.replace(b"\r", b"")

    def press(self, keys):
        self.process.stdin.write(keys.encode())
        self.process.stdin.flush()

    def send(self, text):
        # A boot loader's UART holds 16 bytes, so a line typed at once loses its end.
        for key in text + "\r":
            self.press(key)
            time.sleep(0.05)

    def wait(self, seconds):
        try:
            self.process.wait(seconds)
        except subprocess.TimeoutExpired:
            raise Error("the machine did not stop")

    def close(self):
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        self.log.close()


def machine(arch, disks, extra=(), first=None):
    command = [f"qemu-system-{arch}", "-nographic", "-m", "3072", "-smp", "2", "-nic", "user,model=virtio-net-pci"]
    if arch == "x86_64":
        command += ["-accel", "kvm"] if os.access("/dev/kvm", os.W_OK) else ["-accel", "tcg"]
    elif arch == "aarch64":
        command += ["-M", "virt", "-cpu", "cortex-a57", "-bios", FIRMWARE[arch]]
    else:
        command += ["-M", "virt", "-kernel", FIRMWARE[arch]]
    for number, (path, form) in enumerate(disks):
        command += ["-drive", f"if=none,id=disk{number},format={form},file={path}", "-device",
                    f"virtio-blk-pci,drive=disk{number}" + (",bootindex=0" if number == first else "")]
    return command + list(extra)


def pack(bundle, wanted, archive):
    (bundle / "programs").write_text("".join(f"{row} {name}\n" for row, name in wanted), encoding="utf-8")
    (bundle / "run.sh").write_text(SCRIPT, encoding="utf-8")
    with tarfile.open(archive, "w", format=tarfile.USTAR_FORMAT) as tar:
        for path in sorted(bundle.iterdir()):
            tar.add(path, arcname=path.name)
    size = archive.stat().st_size
    with open(archive, "ab") as file:
        file.write(bytes(-size % 1048576))


def collect(console, devices):
    reads = " || ".join(f"tar -xf {device}" for device in devices)
    console.send(f"mkdir /tmp/targets && cd /tmp/targets && {{ {reads}; }} && sh run.sh")
    output = console.expect(r"\n@@done\n", 3600)
    results = {}
    for match in re.finditer(rb"@@begin (\S+) (\S+) (\d+)\n(.*?)@@end\n", output, re.S):
        results[match[1].decode(), match[2].decode()] = (int(match[3]), match[4])
    return results


def login(console, seconds, password=None):
    console.expect(r"login: ", seconds)
    console.send("root")
    if password:
        console.expect(r"Password:", 60)
        console.send(password)
    console.expect(r"# ", 120)
    console.send("exec /bin/sh")
    console.expect(r"# ", 60)
    console.send("stty -echo")
    console.expect(r"# ", 60)


def freebsd(arch, image, archive, work, log):
    disk = work / "system.qcow2"
    shutil.copyfile(image, disk)
    console = Console(machine(arch, [(disk, "qcow2"), (archive, "raw")]), log)
    try:
        if arch == "x86_64":
            console.expect(r"Autoboot in", 600)
            console.press("3")
            console.expect(r"OK ", 120)
            console.send('set console="comconsole"')
            console.expect(r"OK ", 60)
            console.send("boot")
        login(console, 2400)
        return collect(console, ["/dev/vtbd1"])
    finally:
        console.close()


def netbsd(arch, image, archive, work, log):
    disk = work / "system.img"
    shutil.copyfile(image, disk)
    console = Console(machine(arch, [(disk, "raw"), (archive, "raw")]), log)
    try:
        if arch == "x86_64":
            console.expect(r"will be chosen in", 600)
            console.press("3")
            console.expect(r"\n> ", 120)
            console.send("consdev com0")
            console.expect(r"\n> ", 60)
            console.send("boot")
        login(console, 2400)
        return collect(console, ["/dev/rld1d", "/dev/rld1c"])
    finally:
        console.close()


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *arguments):
        pass


def openbsd(arch, image, archive, work, log):
    disk = work / "system.img"
    with open(disk, "wb") as file:
        file.truncate(8 << 30)
    served = work / "served"
    served.mkdir()
    answers = {"System hostname": "targets", "Password for root account": PASSWORD, "Allow root ssh login": "no",
               "Do you expect to run the X Window System": "no", "Change the default console to com0": "yes",
               "Which speed should com0 use": "115200", "Setup a user": "no", "What timezone are you in": "UTC",
               "Which disk is the root disk": "sd0", "Use (W)hole disk MBR, whole disk (G)PT or (E)dit": "gpt",
               "Location of sets": "disk", "Is the disk partition already mounted": "no", "Set name(s)": "-x* -game* -man* -comp*",
               "Directory does not contain SHA256.sig. Continue without verification": "yes"}
    (served / "install.conf").write_text("".join(f"{question} = {answer}\n" for question, answer in answers.items()), encoding="utf-8")
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Quiet, directory=str(served)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        installer = work / "install.img"
        shutil.copyfile(image, installer)
        console = Console(machine(arch, [(disk, "raw"), (installer, "raw")], ["-no-reboot"], 1 if arch == "x86_64" else None), log)
        try:
            if arch == "x86_64":
                console.expect(r"boot> ", 600)
                console.send("set tty com0")
                console.expect(r"boot> ", 60)
                console.send("boot")
            console.expect(r"\(A\)utoinstall or \(S\)hell\? ", 2400)
            console.send("a")
            console.expect(r"Response file location\?.*", 600)
            console.send(f"http://10.0.2.2:{server.server_port}/install.conf")
            console.wait(5400)
        finally:
            console.close()
    finally:
        server.shutdown()
    console = Console(machine(arch, [(disk, "raw"), (archive, "raw")]), log)
    try:
        login(console, 2400, PASSWORD)
        return collect(console, ["/dev/rsd1c"])
    finally:
        console.close()


SYSTEMS = {"freebsd": freebsd, "netbsd": netbsd, "openbsd": openbsd}


def run(group, image, bundle, wanted, work):
    system, _, arch = group.partition("-")
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    archive = work / "programs.tar"
    pack(Path(bundle), wanted, archive)
    return SYSTEMS[system](arch, image, archive, work, work / "console.log")
