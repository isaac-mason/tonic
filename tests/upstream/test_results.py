import sys
import tempfile
import unittest
from pathlib import Path

import results

LLVM = Path(__file__).resolve().parents[2] / "llvm-project"
if LLVM.is_dir():
    sys.path.insert(0, str(LLVM / "llvm/utils/lit"))
    import expectations


def run(**codes):
    return {name: {"name": name, "code": code, "output": output} for name, (code, output) in codes.items()}


class ResultsTest(unittest.TestCase):
    def test_a_failure_is_sorted_by_what_clang_does(self):
        tonic = run(a=("FAIL", ""), b=("FAIL", ""), c=("TIMEOUT", ""), d=("PASS", ""), e=("XPASS", ""))
        groups = results.report(tonic, run(a=("PASS", ""), b=("FAIL", ""), c=("UNSUPPORTED", ""), e=("XFAIL", "")))
        self.assertEqual(groups["clang passes"], ["a (FAIL, clang: PASS)", "e (XPASS, clang: XFAIL)"])
        self.assertEqual(groups["clang fails too"], ["b (FAIL, clang: FAIL)"])
        self.assertEqual(groups["clang gives no answer"], ["c (TIMEOUT, clang: UNSUPPORTED)"])

    def test_a_reason_is_checked_against_clang(self):
        tonic = run(a=("XFAIL", "excluded.txt:3: fails: musl"), b=("XFAIL", "excluded.txt:4: differs: static"), c=("XFAIL", "own"))
        self.assertEqual(results.select(tonic), ["a", "b"])
        self.assertFalse(any(results.report(tonic, run(a=("FAIL", ""), b=("PASS", ""))).values()))
        self.assertEqual(results.report(tonic, run(a=("PASS", ""), b=("FAIL", "")))["wrong reason"],
                         ["a (excluded.txt:3 says fails, clang: PASS)", "b (excluded.txt:4 says differs, clang: FAIL)"])

    def test_a_test_that_only_clang_runs_is_reported(self):
        tonic = run(a=("UNSUPPORTED", "needs a feature"), b=("UNSUPPORTED", "excluded.txt:3: not shipped"))
        groups = results.report(tonic, run(a=("PASS", ""), b=("PASS", "")))
        self.assertEqual(groups["only clang runs it"], ["a (clang: PASS)"])


@unittest.skipUnless(LLVM.is_dir(), "lit is in the LLVM sources")
class ExpectationsTest(unittest.TestCase):
    def entries(self, line, target="x86_64-unknown-linux-musl"):
        with tempfile.TemporaryDirectory() as directory:
            Path(directory, "there.pass.cpp").touch()
            path = Path(directory, "excluded.txt")
            path.write_text(line + "\n", encoding="utf-8")
            return expectations.read_entries(path, "libcxx", target, directory)

    def test_an_entry_needs_a_reason_and_a_test_that_exists(self):
        for line in ("fails libcxx * there.pass.cpp", "fails libcxx * gone.pass.cpp : reason", "maybe libcxx * * : reason"):
            with self.assertRaises(ValueError):
                self.entries(line)

    def test_an_entry_covers_its_suite_and_target(self):
        self.assertTrue(self.entries("fails libcxx *-musl there.pass.cpp : reason")[0].matches("there.pass.cpp"))
        self.assertEqual(self.entries("fails libcxx *-gnu there.pass.cpp : reason"), [])


if __name__ == "__main__":
    unittest.main()
