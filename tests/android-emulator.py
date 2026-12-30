#!/usr/bin/env python3
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
TARGET = "x86_64-linux-android"
# The oldest system that tonic builds for, and the newest.
IMAGES = {5554: "android-29", 5556: "android-37.0"}
PLACE = "/data/local/tmp/tonic"
EXPECTED = {
    "hello": "hello",
    "hello-debug": "hello",
    "pie": "hello",
    "threads": "threads total=10000 sum=20 len=7",
    "cxx": "cxx shapes=7 a=3 caught=3 sum=1998",
    "cxx-unoptimized": "cxx shapes=7 a=3 caught=3 sum=1998",
    "cxx-shared": "library 2a ok",
    "use-library": "in lib\n42",
    "emulated-tls": "first! 6 first!! 7",
}


def build(tonic, directory):
    subprocess.run([HERE / "programs.sh", tonic, directory], check=True, stdout=subprocess.DEVNULL,
                   env={**os.environ, "TONIC_PROGRAMS_TARGETS": TARGET})
    cxx = [tonic, "c++", "-target", TARGET]
    subprocess.run([*cxx, HERE / "programs/cxx.cpp", "-o", f"cxx-unoptimized-{TARGET}"], check=True, cwd=directory)
    # Code built with the NDK for an Android before 10 finds its thread-locals through the shared libc++.
    tls = [*cxx, "-femulated-tls", "-shared-libstdc++", HERE / "programs/emulated_tls.cpp"]
    subprocess.run([*tls, "-DLIBRARY", "-fPIC", "-shared", "-Wl,-soname,libtls.so", "-o", "libtls.so"], check=True, cwd=directory)
    subprocess.run([*tls, "libtls.so", "-o", f"emulated-tls-{TARGET}"], check=True, cwd=directory)
    return [*(f"{program}-{TARGET}" for program in EXPECTED), f"library-{TARGET}.so", "libtls.so",
            *(f"library-{TARGET}/{name}" for name in ("libthrow.so", "libcatch.so", "libc++_shared.so"))]


def run(files, directory, adb, port):
    def phone(*args, timeout=300):
        return subprocess.run([adb, "-s", f"emulator-{port}", *args], capture_output=True, text=True, timeout=timeout)

    # Programs need the file system, which is there long before the home screen.
    end = time.monotonic() + 120
    while (state := phone("shell", f"mkdir {PLACE} && echo ready")).stdout.strip() != "ready":
        if time.monotonic() > end:
            raise SystemExit(f"{IMAGES[port]} did not start: {state.stderr}\n{Path(directory, f'{port}.log').read_text()[-3000:]}")
        time.sleep(1)
    version = phone("shell", "getprop ro.build.version.release").stdout.strip()
    print(f"Android {version}", flush=True)
    phone("push", *files, PLACE).check_returncode()
    for program, expected in EXPECTED.items():
        result = phone("shell", f"cd {PLACE} && LD_LIBRARY_PATH=. ./{program}-{TARGET}")
        if result.returncode or result.stdout.strip() != expected:
            raise SystemExit(f"Android {version} {program}: exit {result.returncode}, output {result.stdout!r}\n{result.stderr}")
        print(f"Android {version} {program} passed", flush=True)


def main(tonic):
    sdk = Path(os.environ["ANDROID_HOME"])
    tools = max(sdk.glob("cmdline-tools/*/bin"))
    images = {port: f"system-images;{image};default;x86_64" for port, image in IMAGES.items()}
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as directory:
        files = [Path(directory, name) for name in build(Path(tonic).resolve(), directory)]
        os.environ["ANDROID_AVD_HOME"] = directory
        # With no input, a licence that this machine has not accepted stops it here.
        got = subprocess.run([tools / "sdkmanager", "emulator", "platform-tools", *images.values()], stdin=subprocess.DEVNULL,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if got.returncode or any(not Path(sdk, *image.split(";")).is_dir() for image in images.values()):
            raise SystemExit(f"cannot get {', '.join(images.values())}:\n{got.stdout[-3000:]}")
        # This makes the key that a newer Android reads as it starts, and lets no other computer in without.
        adb = sdk / "platform-tools/adb"
        subprocess.run([adb, "start-server"], check=True)
        emulators = []
        try:
            # Android 17 does not start in the memory that an emulator gives it by itself.
            for port, image in images.items():
                subprocess.run([tools / "avdmanager", "create", "avd", "-n", str(port), "-k", image], input="no\n", check=True,
                               stdout=subprocess.DEVNULL, text=True)
                with open(Path(directory, f"{port}.log"), "w") as log:
                    emulators.append(subprocess.Popen(
                        [sdk / "emulator/emulator", "-avd", str(port), "-port", str(port), "-no-window", "-no-audio", "-no-boot-anim",
                         "-no-snapshot", "-no-metrics", "-memory", "4096", "-gpu", "swiftshader_indirect"], stdout=log, stderr=log))
            for port in images:
                run(files, directory, adb, port)
        finally:
            for emulator in emulators:
                emulator.kill()
                emulator.wait()


if __name__ == "__main__":
    main(sys.argv[1])
