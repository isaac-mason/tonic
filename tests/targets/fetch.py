#!/usr/bin/env python3
import argparse
import gzip
import hashlib
import lzma
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def pins():
    found = {}
    for line in (HERE / "pins.txt").read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            name, kind, sha, address = line.split()
            found.setdefault(name, []).append((kind, sha, address))
    return found


def download(address, sha, path):
    subprocess.run(["curl", "-sSfL", "--retry", "5", "--retry-all-errors", "-o", str(path), address], check=True)
    digest = hashlib.sha256()
    with open(path, "rb") as file:
        while block := file.read(1 << 20):
            digest.update(block)
    if digest.hexdigest() != sha:
        raise SystemExit(f"fetch: {address} is {digest.hexdigest()}, pinned {sha}")


def merge_usr(root):
    for name in ("lib", "lib32", "lib64", "libx32"):
        if (root / "usr" / name).is_dir() and not (root / name).exists():
            (root / name).symlink_to(f"usr/{name}")


def keep_inside(root):
    for directory, folders, files in os.walk(root):
        for path in (Path(directory) / name for name in folders + files):
            if path.is_symlink() and os.path.isabs(link := os.readlink(path)):
                path.unlink()
                path.symlink_to(os.path.relpath(root / link.lstrip("/"), path.parent))
    (root / "etc").mkdir(exist_ok=True)
    (root / "etc/ld.so.cache").write_bytes(b"")


def unpack(kind, path, directory, name):
    root = directory / name
    if kind == "image":
        opener = {".xz": lzma.open, ".gz": gzip.open}.get(path.suffix, open)
        with opener(path, "rb") as source, open(root, "wb") as target:
            shutil.copyfileobj(source, target, 1 << 20)
        return
    root.mkdir(exist_ok=True)
    if kind == "deb":
        subprocess.run(["dpkg-deb", "-x", str(path), str(root)], check=True)
    else:
        result = subprocess.run(["tar", "-xf", str(path), "-C", str(root), "--exclude=./dev/*", "--no-same-owner"])
        if result.returncode:
            raise SystemExit(f"fetch: cannot unpack {path.name}")


def main():
    parser = argparse.ArgumentParser(description="Fetch pinned images and libraries of tests/targets/pins.txt.")
    parser.add_argument("directory")
    parser.add_argument("names", nargs="*")
    parser.add_argument("--rows", action="store_true", help="read row names from standard input and fetch their libraries")
    arguments = parser.parse_args()
    names = set(arguments.names)
    if arguments.rows:
        wanted = set(sys.stdin.read().split())
        for line in (HERE.parent / "targets.txt").read_text(encoding="utf-8").splitlines():
            if line and not line.startswith("#"):
                fields = line.split("|")
                if fields[0] in wanted and fields[16] != "-":
                    names.add(fields[16])
    table = pins()
    unknown = sorted(names - set(table))
    if unknown:
        raise SystemExit(f"fetch: nothing is pinned for {unknown}")
    directory = Path(arguments.directory).resolve()
    directory.mkdir(parents=True, exist_ok=True)
    for name in sorted(names):
        for kind, sha, address in table[name]:
            path = directory / address.rsplit("/", 1)[1]
            download(address, sha, path)
            unpack(kind, path, directory, name)
            os.remove(path)
        if table[name][0][0] == "deb":
            merge_usr(directory / name)
            keep_inside(directory / name)
        print(f"fetched {name}", flush=True)


if __name__ == "__main__":
    main()
