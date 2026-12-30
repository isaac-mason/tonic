#!/usr/bin/env python3
"""Extract the public Android sysroot and the libraries used to check it."""

import base64
import re
import subprocess
import sys
import tarfile
from pathlib import Path, PurePosixPath

AOSP = "https://android.googlesource.com/platform"
# The NDK release whose branch holds each pinned commit. The headers ask for it in android/ndk-version.h.
NDK = {"d3a4496257f6e19fe25dd960a8ceee1d848a31a8": 30}
TARGETS = ("aarch64-linux-android", "x86_64-linux-android")

# The NDK drops these on case-insensitive hosts. Use the same set everywhere,
# before extraction, so the result never depends on the checkout filesystem.
OMIT = {
    "linux/netfilter_ipv4/ipt_ECN.h",
    "linux/netfilter_ipv4/ipt_TTL.h",
    "linux/netfilter_ipv6/ip6t_HL.h",
    "linux/netfilter/xt_CONNMARK.h",
    "linux/netfilter/xt_DSCP.h",
    "linux/netfilter/xt_MARK.h",
    "linux/netfilter/xt_RATEEST.h",
    "linux/netfilter/xt_TCPMSS.h",
}


def fetch(url, path):
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        part = path.with_suffix(".part")
        subprocess.run(["curl", "-fsSL", "--retry", "4", "-o", part, url], check=True)
        part.replace(path)
    return path


def platform(cache, commit, output, reference):
    if commit not in NDK:
        raise SystemExit(f"tools/android.py: say in NDK which release holds {commit}")
    archive = fetch(f"{AOSP}/prebuilts/ndk/+archive/{commit}/platform/sysroot.tar.gz", cache / f"{commit}.tar.gz")
    headers = set()
    omitted = set()
    with tarfile.open(archive) as files:
        for member in files:
            if member.isdir():
                continue
            path = PurePosixPath(member.name)
            if path.is_absolute() or ".." in path.parts or not member.isfile():
                raise SystemExit(f"unexpected Android sysroot member {path}")
            if member.name == "NOTICE":
                dest = output / path
            elif path.parts[:2] == ("usr", "include"):
                name = path.relative_to("usr/include")
                if name.parts[0].endswith(("-android", "-androideabi")) and name.parts[0] not in TARGETS:
                    continue
                if str(name) in OMIT:
                    omitted.add(str(name))
                    continue
                if str(name).lower() in headers:
                    raise SystemExit(f"Android header collision at {name}")
                headers.add(str(name).lower())
                dest = output / "include" / name
            elif (path.parts[:2] == ("usr", "lib") and len(path.parts) == 5 and path.parts[2] in TARGETS
                  and path.parts[3].isdigit() and int(path.parts[3]) >= 29 and path.suffix == ".so"):
                dest = reference / path.relative_to("usr/lib")
            else:
                continue
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(files.extractfile(member).read())
    if omitted != OMIT or not all(name.lower() in headers for name in OMIT):
        raise SystemExit("Android kernel header collisions changed")
    # As ndkversionheadergenerator.py of the NDK writes it.
    version = output / "include/android/ndk-version.h"
    if version.exists():
        raise SystemExit("the Android sysroot names its own NDK")
    version.write_text(f"""#pragma once

#define __ANDROID_NDK__ 1
#define __NDK_MAJOR__ {NDK[commit]}
#define __NDK_MINOR__ 0
#define __NDK_BETA__ 0
#define __NDK_BUILD__ 0
#define __NDK_CANARY__ 0
""", newline="\n")
    print(f"Android: {len(headers)} headers, {len(omitted)} case collisions")


def source(cache, project, commit, path):
    url = f"{AOSP}/{project}/+/{commit}/{path}?format=TEXT"
    data = fetch(url, cache / commit / (path + ".b64")).read_bytes()
    return base64.b64decode(data, validate=True)


def maps(cache, output, reference):
    output.mkdir(parents=True)
    libraries = []
    manifest = Path(__file__).with_name("android-maps.txt")
    for line in manifest.read_text().splitlines():
        project, commit, *paths = line.split()
        for path in paths:
            name = Path(path).name.removesuffix(".map.txt")
            (output / Path(path).name).write_bytes(source(cache, project, commit, path))
            directory = PurePosixPath(path).parent
            if directory.name == "src":
                directory = directory.parent
            bp = source(cache, project, commit, str(directory / "Android.bp")).decode()
            blocks = re.findall(r"^ndk_library \{(.*?)^\}", bp, re.M | re.S)
            block, = (block for block in blocks if f'name: "{name}"' in block)
            fields = dict(re.findall(r'(\w+): "([^"]+)"', block))
            if directory / fields["symbol_file"] != PurePosixPath(path):
                raise SystemExit(f"unexpected Android symbol file for {name}")
            first = fields["first_version"]
            versioned = fields.get("unversioned_until", first)
            libraries.append(f"{name} {first} {versioned}\n")
    expected = {path.stem for path in reference.glob("*/*/*.so")}
    if len(libraries) != len(expected) or {row.split()[0] for row in libraries} != expected:
        raise SystemExit("Android map inventory differs from the platform libraries")
    (output / "libraries").write_bytes("".join(sorted(libraries)).encode())


def start_files(cache, output):
    manifest = Path(__file__).with_name("android-maps.txt")
    bionic, = (row.split()[1] for row in manifest.read_text().splitlines() if row.startswith("bionic "))
    files = ["arch-common/bionic/" + name for name in (
        "crtbegin.c", "crtbegin_so.c", "crtend.S", "crtend_so.S", "crt_pad_segment.S",
        "__dso_handle.h", "__dso_handle_so.h", "atexit.h", "pthread_atfork.h",
    )]
    files += ["bionic/libc_init_common.h", "arch-common/bionic/asm_multiarch.h", "private/bionic_asm.h",
              "private/bionic_asm_arm64.h", "private/bionic_asm_x86_64.h", "private/bionic_asm_note.h"]
    for path in files:
        dest = output / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(source(cache, "bionic", bionic, "libc/" + path))
    ndk = "687f4b2409deb7d7dd898662156647aca0164333"
    (output / "crtbrand.S").write_bytes(source(cache, "ndk", ndk, "sources/crt/crtbrand.S"))


if __name__ == "__main__":
    cache, commit, output, reference = sys.argv[1:]
    platform(Path(cache), commit, Path(output), Path(reference))
    maps(Path(cache), Path(output) / "maps", Path(reference))
    start_files(Path(cache), Path(output) / "crt")
