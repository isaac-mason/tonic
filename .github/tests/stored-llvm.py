#!/usr/bin/env python3
import hashlib
import io
import os
import re
import subprocess
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

GITHUB = Path(__file__).resolve().parents[1]
HOSTS = {"aarch64-linux", "aarch64-macos", "aarch64-windows", "x86_64-linux", "x86_64-macos", "x86_64-windows"}
GH = """#!/bin/sh
case $2 in
*/actions/runs/7) cat "$FAKE/made" ;;
*/actions/runs/7/artifacts*name=llvm-release-x86_64-macos) cat "$FAKE/id" ;;
*) echo "unexpected $*" >&2; exit 9 ;;
esac
"""
CURL = """#!/bin/sh
for last; do :; done
while [ $# -gt 0 ]; do
    case $1 in
    -r) range=$2 ;;
    -o) output=$2 ;;
    esac
    shift
done
case $last in
https://api.github.com/repos/o/r/actions/artifacts/5/zip)
    [ "$(cat)" = "Authorization: Bearer token" ] || exit 22
    printf https://store/5
    ;;
https://store/5)
    [ "${range%-*}" != "$(cat "$FAKE/broken" 2> /dev/null)" ] || exit 28
    i=0
    while [ -e "$FAKE/broken" ] && [ $i -lt 3000 ]; do : > "$output.$((i += 1))" || exit 23; done
    tail -c "+$((${range%-*} + 1))" "$FAKE/zip" | head -c "$((${range#*-} - ${range%-*} + 1))" > "$output"
    ;;
*) echo "unexpected $last" >&2; exit 9 ;;
esac
"""


class StoredLlvm(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.fake = Path(scratch.name)
        for name, text in (("gh", GH), ("curl", CURL)):
            (self.fake / name).write_text(text)
            (self.fake / name).chmod(0o755)
        (self.fake / "made").write_text(".github/workflows/llvm.yml main o/r success\n")
        self.digest = self.store("the library")
        self.out = self.fake / "out"
        self.out.mkdir()
        (self.out / "old").write_text("old")

    def store(self, text):
        archive = io.BytesIO()
        with tarfile.open(fileobj=archive, mode="w") as tar:
            entry = tarfile.TarInfo("./lib.a")
            entry.size = len(text)
            tar.addfile(entry, io.BytesIO(text.encode()))
        with zipfile.ZipFile(self.fake / "zip", "w") as target:
            target.writestr("llvm-release-x86_64-macos.tar", archive.getvalue())
        (self.fake / "id").write_text(f"5 {(self.fake / 'zip').stat().st_size}\n")
        return hashlib.sha256(archive.getvalue()).hexdigest()

    def take(self, *rows):
        (self.fake / "list").write_text("# a comment\n" + "".join(f"{row}\n" for row in rows))
        environment = dict(os.environ, PATH=f"{self.fake}:{os.environ['PATH']}", FAKE=str(self.fake),
                           LLVM_LIST=str(self.fake / "list"), GITHUB_REPOSITORY="o/r", GH_TOKEN="token")
        return subprocess.run(["bash", GITHUB / "scripts/stored-llvm.sh", "x86_64-macos", self.out], env=environment,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def refuse(self, message, *rows):
        result = self.take(*rows)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn(message, result.stdout)
        self.assertEqual([path.name for path in self.out.iterdir()], ["old"])

    def test_takes_the_pinned_archive(self):
        result = self.take(f"aarch64-macos {'0' * 64} 6", f"x86_64-macos {self.digest} 7")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual({path.name: path.read_text() for path in self.out.iterdir()}, {"lib.a": "the library"})

    def test_fails_when_a_part_does(self):
        (self.fake / "broken").write_text("0")
        result = self.take(f"x86_64-macos {self.digest} 7")
        self.assertEqual(result.returncode, 28, result.stdout)
        self.assertEqual([path.name for path in self.out.iterdir()], ["old"])

    def test_refuses_any_other(self):
        row = f"x86_64-macos {self.digest} 7"
        self.store("another library")
        self.refuse("pinned", row)

    def test_refuses_an_unclear_list(self):
        row = f"x86_64-macos {self.digest} 7"
        for rows in ((), (row, row), (f"x86_64-macos {self.digest}",), (f"{row} 8",), (f"x86_64-macos {self.digest[:12]} 7",),
                     ("x86_64-macos latest 7",), (f"x86_64-macos {self.digest} main",)):
            self.refuse("no single LLVM", *rows)

    def test_compiler(self):
        name = "tonic-aarch64-linux-1.2.3-alpha.1"
        archive = self.fake / f"{name}.tar.xz"
        with tarfile.open(archive, "w:xz") as tar:
            tar.add(self.fake / "id", f"{name}/tonic")
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        (self.fake / "curl").write_text('#!/bin/sh\nfor last; do :; done\necho "$last" > "$FAKE/url"\ncp "$FAKE/' + archive.name + '" "$8"\n')
        (self.fake / "curl").chmod(0o755)
        for row, message in ((f"compiler {digest} 1.2.3-alpha.1", None), (f"compiler {'0' * 64} 1.2.3-alpha.1", "pinned"),
                             (f"compiler {digest} 1.2.3-alpha.1 more", "no single compiler"), (f"compiler {digest} ../1", "no single compiler"),
                             (f"compiler {digest} 1.2.3-alpha.1\ncompiler {digest} 1.2.3-alpha.1", "no single compiler"), ("", "no single compiler")):
            with self.subTest(row):
                (self.fake / "list").write_text(f"{row}\n")
                out, build = self.fake / f"compiler{abs(hash(row))}", self.fake / f"build{abs(hash(row))}"
                environment = dict(os.environ, PATH=f"{self.fake}:{os.environ['PATH']}", FAKE=str(self.fake), TONIC_BUILD=str(build),
                                   LLVM_LIST=str(self.fake / "list"), GITHUB_REPOSITORY="o/r")
                result = subprocess.run(["bash", GITHUB / "scripts/stored-compiler.sh", out], env=environment,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                self.assertEqual(result.returncode == 0, message is None, result.stdout)
                self.assertEqual((out / "tonic").exists(), message is None)
                self.assertIn(message or name, result.stdout)
        self.assertEqual((self.fake / "url").read_text(), f"https://github.com/o/r/releases/download/v1.2.3-alpha.1/{name}.tar.xz\n")

    def test_refuses_any_other_run(self):
        for made in ("llvm.yml main o/r failure", "llvm.yml main o/r null", "llvm.yml other o/r success", "speed.yml main o/r success", "llvm.yml main fork/r success"):
            with self.subTest(made):
                (self.fake / "made").write_text(f".github/workflows/{made}\n")
                self.refuse("not a green run of llvm.yml on main", f"x86_64-macos {self.digest} 7")

    def test_names_an_archive_that_is_gone(self):
        (self.fake / "id").write_text("")
        self.refuse("no longer holds", f"x86_64-macos {self.digest} 7")

    def test_current_list(self):
        rows = [line.split() for line in (GITHUB / "llvm.txt").read_text().splitlines() if line and not line.startswith("#")]
        self.assertEqual(rows[0][0], "compiler")
        self.assertEqual(sorted(row[0] for row in rows[1:]), sorted(HOSTS))
        for row in rows:
            self.assertEqual(len(row), 3)
            self.assertTrue(re.fullmatch("[0-9a-f]{64}", row[1]))


if __name__ == "__main__":
    unittest.main()
