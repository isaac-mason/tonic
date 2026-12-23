import statistics
import subprocess
import sys
import time

ROUNDS = 200
LIMIT = 1.08


def timed(command):
    start = time.perf_counter_ns()
    subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
    return (time.perf_counter_ns() - start) / 1e6


def main():
    tonic, target = sys.argv[1:]
    slow = 0
    for name, host, named in (
        ("--version", [tonic, "--version"], [tonic, "cc", "-target", target, "--version"]),
        ("cc", [tonic, "cc", "-dumpmachine"], [tonic, "cc", "-target", target, "-dumpmachine"]),
    ):
        commands = [host, named]
        times = {id(command): [] for command in commands}
        for command in commands:
            timed(command)
        for _ in range(ROUNDS):
            for command in commands:
                times[id(command)].append(timed(command))
            commands.reverse()
        found, given = (statistics.median(times[id(command)]) for command in (host, named))
        print(f"startup: {name}: {found:.2f} ms finding the host, {given:.2f} ms with -target {target}")
        if found > given * LIMIT:
            print(f"startup: {name}: finding the host takes {100 * (found / given - 1):.0f}% longer than naming it, over {100 * (LIMIT - 1):.0f}%")
            slow = 1
    return slow


if __name__ == "__main__":
    sys.exit(main())
