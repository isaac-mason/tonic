#!/usr/bin/env python3
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / ".github/scripts"))
sys.dont_write_bytecode = True
from fault_groups import TABLE, groups, rows

HOSTS = ("x86_64-linux", "aarch64-linux", "aarch64-macos")


class Faults(unittest.TestCase):
    def test_every_row_has_a_patch(self):
        lines = [line for line in TABLE.read_text(encoding="utf-8").splitlines() if line.strip() and not line.startswith("#")]
        named = [line.split("|")[0].strip() for line in lines]
        patches = sorted(path.stem for path in TABLE.parent.glob("*.patch"))
        self.assertEqual(sorted(named), patches)
        self.assertTrue({line.split("|")[1].strip() for line in lines} <= {"any", *HOSTS})

    def test_every_patch_applies(self):
        for path in sorted(TABLE.parent.glob("*.patch")):
            with self.subTest(path.stem):
                result = subprocess.run(["git", "apply", "--check", path], cwd=ROOT, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_every_row_runs_once(self):
        for host in HOSTS:
            found = rows(host, [])
            for size in (1, 4, 100):
                split = groups(found, size)
                self.assertTrue(all(len(group.split()) <= size for group in split))
                self.assertEqual(sorted(" ".join(split).split()), sorted(fault for _, fault in found))

    def test_unknown_names_fail(self):
        with self.assertRaises(SystemExit):
            rows(HOSTS[0], ["no-such-fault"])


unittest.main()
