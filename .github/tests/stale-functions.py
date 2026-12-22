#!/usr/bin/env python3
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "scripts/stale-functions.py"
SYMBOLS = """---------------- (LTO,CODE) external __Z4real
---------------- (LTO,CODE) weak private external __Z6inlinev
0000000000000010 (__TEXT,__text) private external __Z6hiddenv
"""


def warning(file, name, count):
    return (f"warning: {file}: function control flow change detected (hash mismatch) {name} Hash = 7 up to {count} count discarded "
            "[-Wbackend-plugin]\n")


class StaleFunctions(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)

    def run_script(self, log, *lookup):
        (self.work / "log").write_text(log)
        return subprocess.run([sys.executable, "-B", SCRIPT, "a-host", self.work / "log", *lookup], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)

    def test_splits_the_functions(self):
        source, llvm = "/build/tonic/tonic/src/a.cpp", "/build/tonic/tonic/llvm-project/llvm/lib/B.cpp"
        log = (warning(source, "_Z4real", 1000) + warning(source, "main", 3) + warning(llvm, "_ZN12_GLOBAL__N_11aEv", 5) * 2 +
               warning(llvm, "_Z6hiddenv", 6) + warning(llvm, "_Z6inlinev", 90) + warning(llvm, "_Z4gonev", 10) + "[1/2] Building\n")
        nm = self.work / "nm"
        nm.write_text(f"#!/bin/sh\ncat <<'EOF'\n{SYMBOLS}EOF\n")
        nm.chmod(0o755)
        (self.work / "lib.a").write_text("")
        result = self.run_script(log, nm, self.work)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(result.stdout.splitlines(), [
            "a-host: functions that the profile does not match: tonic: 2 (up to 1,003 counts), LLVM: 2 (up to 11 counts), "
            "inline: 2 (up to 100 counts)",
            "  llvm-project/llvm/lib/B.cpp _Z6hiddenv", "  llvm-project/llvm/lib/B.cpp _ZN12_GLOBAL__N_11aEv", "  src/a.cpp _Z4real",
            "  src/a.cpp main"])

    def test_reads_windows_paths_without_objects(self):
        result = self.run_script(warning(r"D:\a\tonic\tonic\src\a.cpp", "main", 3))
        self.assertEqual(result.stdout.splitlines(), [
            "a-host: functions that the profile does not match: tonic: 1 (up to 3 counts), LLVM: 0 (up to 0 counts), "
            "inline: not reported by LLVM for this target", "  src/a.cpp main"])

    def test_refuses_a_folder_without_objects(self):
        self.assertNotEqual(self.run_script("", "nm", self.work).returncode, 0)


unittest.main()
