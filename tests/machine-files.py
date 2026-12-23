import ctypes
import glob
import os
import select
import struct
import subprocess
import sys

IN_OPEN = 0x20
RUNS = 3
libc = ctypes.CDLL(None, use_errno=True)


def opened(paths, action):
    queue = libc.inotify_init1(os.O_NONBLOCK | os.O_CLOEXEC)
    if queue < 0:
        raise OSError(ctypes.get_errno(), "inotify_init1")
    try:
        watched = {}
        for path in paths:
            number = libc.inotify_add_watch(queue, os.fsencode(path), IN_OPEN)
            if number < 0:
                raise OSError(ctypes.get_errno(), "inotify_add_watch", path)
            watched[number] = path
        action()
        found = set()
        while select.select([queue], [], [], 0)[0]:
            events = os.read(queue, 65536)
            at = 0
            while at < len(events):
                number, _, _, length = struct.unpack_from("iIII", events, at)
                found.add(watched[number])
                at += struct.calcsize("iIII") + length
        return found
    finally:
        os.close(queue)


def main():
    tonic = os.path.realpath(sys.argv[1])
    names = ["/etc/os-release", "/etc/lsb-release", "/etc/redhat-release", "/etc/debian_version", "/etc/SuSE-release"]
    paths = sorted({os.path.realpath(name) for name in names if os.path.isfile(name)})
    paths += sorted(path for path in glob.glob("/usr/lib/gcc/*") + glob.glob("/usr/lib64/gcc/*") if os.path.isdir(path))
    if not paths:
        print("machine-files: this machine has none of the files")
        return 1

    def open_all():
        for path in paths:
            os.close(os.open(path, os.O_RDONLY))

    if opened(paths, open_all) != set(paths):
        print("machine-files: the watch misses a file that is opened")
        return 1
    failed = 0
    for arguments in (["--version"], ["cc", "--version"], ["cc", "-dumpmachine"]):
        runs = [opened([tonic, *paths], lambda: subprocess.run([tonic, *arguments], check=True, stdout=subprocess.DEVNULL)) for _ in range(RUNS)]
        if not all(tonic in run for run in runs):
            print(f"machine-files: {' '.join(arguments)}: the watch did not see tonic start")
            return 1
        for path in sorted(set.intersection(*runs) - {tonic}):
            print(f"machine-files: {' '.join(arguments)} opens {path}")
            failed = 1
    if not failed:
        print(f"machine-files: tonic opens none of {len(paths)} files and folders of the machine")
    return failed


if __name__ == "__main__":
    sys.exit(main())
