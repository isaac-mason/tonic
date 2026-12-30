#!/usr/bin/env python3
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TARGET = "aarch64-ios-simulator"
EXPECTED = {
    "hello": "hello",
    "hello-debug": "hello",
    "threads": "threads total=10000 sum=20 len=7",
    "cxx": "cxx shapes=7 a=3 caught=3 sum=1998",
    "cxx-unoptimized": "cxx shapes=7 a=3 caught=3 sum=1998",
    "use-library": "in lib\n42",
}


def simctl(*args):
    return subprocess.run(["xcrun", "simctl", *args], check=True, capture_output=True, text=True, timeout=600).stdout


def phone():
    devices = json.loads(simctl("list", "-j", "devices", "available"))["devices"]
    for runtime in sorted(devices, reverse=True):
        for device in devices[runtime]:
            if ".iOS-" in runtime and device["name"].startswith("iPhone"):
                print(f"{device['name']}, {runtime.rpartition('.')[2]}", flush=True)
                return device["udid"]
    raise SystemExit("Xcode has no iPhone simulator")


def main(tonic):
    with tempfile.TemporaryDirectory() as directory:
        subprocess.run([HERE / "programs.sh", Path(tonic).resolve(), directory], check=True, stdout=subprocess.DEVNULL,
                       env={**os.environ, "TONIC_PROGRAMS_TARGETS": TARGET})
        # Without optimization a program exports templates of std that dyld could join with the system's libc++.
        subprocess.run([tonic, "c++", "-target", TARGET, HERE / "programs/cxx.cpp", "-o",
                        f"{directory}/cxx-unoptimized-{TARGET}"], check=True)
        device = phone()
        simctl("boot", device)
        try:
            simctl("bootstatus", device)
            for program, expected in EXPECTED.items():
                result = subprocess.run(["xcrun", "simctl", "spawn", device, f"{directory}/{program}-{TARGET}"],
                                        capture_output=True, text=True, timeout=600)
                if result.returncode or result.stdout.strip() != expected:
                    raise SystemExit(f"{program}: exit {result.returncode}, output {result.stdout!r}\n{result.stderr}")
                print(f"{TARGET} {program} passed", flush=True)
        finally:
            simctl("shutdown", device)


if __name__ == "__main__":
    main(sys.argv[1])
