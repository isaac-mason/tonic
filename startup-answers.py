import os, platform, re, struct, subprocess, sys
here = os.getcwd()
open("m.c", "w").write("int main(void){return 0;}\n")
def answer(side, image, mount=None, missing=False):
    # tonic itself is the entry point, so the container's own C library may be broken
    extra = ["-v", f"{mount[0]}:{mount[1]}:ro"] if mount else []
    out = []
    for args in (["cc", "-###", "-c", "/w/m.c", "-o", "/tmp/m.o"], ["--version"], ["cc", "-dumpmachine"]):
        r = subprocess.run(["docker", "run", "--rm", "-v", f"{here}:/w:ro", *extra, "-e", "TONIC_GLOBAL_CACHE_DIR=/tmp/c", "--entrypoint", f"/w/{side}-own/tonic", image, *args], capture_output=True, text=True)
        text = r.stdout + r.stderr
        out.append((r.returncode, tuple(sorted(set(re.findall(r'__GLIBC_MINOR__=\d+|Target: \S+|"-triple" "[^"]*"|^\S+-linux-\S+$|error: .*', text, re.M))))))
    return out
bad = 0
def compare(label, image, expect=None, **more):
    global bad
    a, b = answer("before", image, **more), answer("fixed", image, **more)
    if a[1][0] != 0 or b[1][0] != 0: print("BAD tonic does not start"); bad += 1
    want = a if expect is None else expect(b)
    ok = b == a if expect is None else want
    bad += not ok
    print("SAME" if a == b else "DIFFERENT", "ok" if ok else "BAD", label, "|", b, "" if a == b else f"| before {a}", flush=True)
    return a, b
for image in ("debian:stable-slim", "ubuntu:20.04", "ubuntu:24.04", "fedora:latest", "almalinux:8", "amazonlinux:2", "opensuse/leap:15.6", "alpine:latest", "alpine:3.12", "busybox:musl", "busybox:glibc"):
    compare(image, image)
if platform.machine() == "x86_64": compare("archlinux:latest", "archlinux:latest")
image = "ubuntu:24.04"
path = f"/usr/lib/{platform.machine()}-linux-gnu/libc.so.6"
data = subprocess.run(["docker", "run", "--rm", image, "cat", path], capture_output=True, check=True).stdout
shoff, = struct.unpack_from("<Q", data, 40)
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 58)
heads = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize) for i in range(shnum)]
names = heads[shstrndx][4]
index = {data[names + h[0]:data.index(b"\0", names + h[0])]: i for i, h in enumerate(heads)}
def section(n): return heads[index[n]]
def odd(name, change, expect=None):
    copy = bytearray(data); copy = change(copy) or copy
    file = f"{here}/libc-{name}"; open(file, "wb").write(copy); os.chmod(file, 0o755)
    return compare("libc " + name, image, expect=expect, mount=(file, path))
def put(fmt, at, *v): return lambda d: struct.pack_into(fmt, d, at, *v)
def no_headers(d): struct.pack_into("<Q", d, 40, 0); struct.pack_into("<HHH", d, 58, 0, 0, 0)
s = section(b".dynstr"); at = shoff + index[b".dynstr"] * shentsize
odd("unchanged", lambda d: None)
odd("no-section-headers", no_headers)
odd("headers-past-the-end", put("<Q", 40, len(data) + 4096))
odd("no-name-table", put("<H", 62, 0))
odd("dynstr-renamed", put("<I", at, section(b".text")[0]))
odd("dynstr-past-the-end", put("<Q", at + 24, len(data) + 4096))
odd("dynstr-empty", put("<Q", at + 32, 0))
odd("text-file", lambda d: bytearray(b"GROUP ( /lib/libc.so.6 )\n"))
odd("empty", lambda d: bytearray())
odd("cut-short", lambda d: d[:100])
ro = section(b".rodata")
def decoy(d): d[ro[4] + 64:ro[4] + 64 + 11] = b"GLIBC_2.99\0"
odd("a-later-name-in-its-data", decoy, expect=lambda b: "__GLIBC_MINOR__=39" in b[0][1])
env = subprocess.run(["docker", "run", "--rm", image, "cat", "/usr/bin/env"], capture_output=True, check=True).stdout
phoff, = struct.unpack_from("<Q", env, 32); phnum, = struct.unpack_from("<H", env, 56)
interp, = [phoff + 56 * i for i in range(phnum) if struct.unpack_from("<I", env, phoff + 56 * i)[0] == 3]
at, size = struct.unpack_from("<Q", env, interp + 8)[0], struct.unpack_from("<Q", env, interp + 32)[0]
print("env", len(env), "headers at", phoff, "interpreter at", at, env[at:at + size])
def odd_env(name, copy, expect=None):
    file = f"{here}/env-{name}"; open(file, "wb").write(copy); os.chmod(file, 0o755)
    a, b = compare("env " + name, image, mount=(file, "/usr/bin/env"))
    if expect and expect not in str(b): globals().__setitem__("bad", bad + 1); print("BAD env", name, "wanted", expect)
def far(where):
    d = bytearray(env) + bytes(where - len(env) if where > len(env) else 0); new = len(d); d += env[at:at + size]
    d[at:at + size] = bytes(size); struct.pack_into("<Q", d, interp + 8, new); return bytes(d)
def across():
    d = bytearray(env); start = 4096 - 8; d[start:start + size] = env[at:at + size]; d[at:at + size] = bytes(size); struct.pack_into("<Q", d, interp + 8, start); return bytes(d)
def far_headers():
    d = bytearray(env); new = (len(d) + 15) // 16 * 16; d += bytes(new - len(d)) + env[phoff:phoff + 56 * phnum]; struct.pack_into("<Q", d, 32, new); return bytes(d)
odd_env("interpreter-past-4-KB", far(0), "GLIBC_MINOR__=39")
odd_env("interpreter-across-4-KB", across(), "GLIBC_MINOR__=39")
odd_env("headers-past-4-KB", far_headers(), "GLIBC_MINOR__=39")
odd_env("script", b"#!/bin/sh\nexec true\n", "GLIBC_MINOR__=39")
odd_env("script-of-script", b"#! /usr/local/bin/none\n")
odd_env("static-busybox", subprocess.run(["docker", "run", "--rm", "busybox:musl", "cat", "/bin/busybox"], capture_output=True, check=True).stdout, "linux-musl")
odd_env("cut-at-3000", env[:3000])
odd_env("cut-at-100", env[:100])
odd_env("empty", b"")
subprocess.run(["docker", "build", "-q", "-t", "nolibc", "-"], input=f"FROM {image}\nRUN find / -xdev -name libc.so.6 -exec rm {{}} +\n", text=True, check=True)
compare("no libc.so.6", "nolibc")
sys.exit(bad != 0)
