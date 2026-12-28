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
*/actions/runs/7/artifacts*name=llvm-release-x86_64-macos) cat "$FAKE/id" ;;
*/actions/artifacts/5/zip) cat "$FAKE/zip" ;;
*) echo "unexpected $*" >&2; exit 9 ;;
esac
"""


class StoredLlvm(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.fake = Path(scratch.name)
        (self.fake / "gh").write_text(GH)
        (self.fake / "gh").chmod(0o755)
        (self.fake / "id").write_text("5\n")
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
        return hashlib.sha256(archive.getvalue()).hexdigest()

    def take(self, *rows):
        (self.fake / "list").write_text("# a comment\n" + "".join(f"{row}\n" for row in rows))
        environment = dict(os.environ, PATH=f"{self.fake}:{os.environ['PATH']}", FAKE=str(self.fake),
                           LLVM_LIST=str(self.fake / "list"), GITHUB_REPOSITORY="o/r")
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

    def test_refuses_any_other(self):
        row = f"x86_64-macos {self.digest} 7"
        self.store("another library")
        self.refuse("pinned", row)

    def test_refuses_an_unclear_list(self):
        row = f"x86_64-macos {self.digest} 7"
        for rows in ((), (row, row), (f"x86_64-macos {self.digest}",), (f"{row} 8",), (f"x86_64-macos {self.digest[:12]} 7",),
                     ("x86_64-macos latest 7",), (f"x86_64-macos {self.digest} main",)):
            self.refuse("no single LLVM", *rows)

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
