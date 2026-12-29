#!/usr/bin/env python3
"""Extract the public Android sysroot and the libraries used to check it."""

import subprocess
import sys
import tarfile
from pathlib import Path, PurePosixPath

AOSP = "https://android.googlesource.com/platform"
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
    print(f"Android: {len(headers)} headers, {len(omitted)} case collisions")


if __name__ == "__main__":
    cache, commit, output, reference = sys.argv[1:]
    platform(Path(cache), commit, Path(output), Path(reference))

