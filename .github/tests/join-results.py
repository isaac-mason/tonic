#!/usr/bin/env python3
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "scripts/join_results.py"


class Join(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        for name, files in (("results-a", {"durations.json": "1", "programs.txt": "p", "inputs.json": "i", "failure-stage": "bar\n"}),
                            ("results-a-features", {"durations.json": "2", "asan.txt": "s", "inputs.json": "i", "failure-stage": "real\n"})):
            for file, text in files.items():
                self.write(name, file, text)

    def write(self, name, file, text):
        (self.root / name).mkdir(exist_ok=True)
        (self.root / name / file).write_text(text)

    def join(self, *parts, windows=""):
        return subprocess.run([sys.executable, "-B", SCRIPT, self.root, *(parts or ("features",))], stderr=subprocess.PIPE, encoding="utf-8",
                              env=dict(os.environ, WINDOWS_PARTS=windows))

    def test_joins_both_parts(self):
        self.write("results-a-features", "cache-all.txt", "cache")
        self.assertEqual(self.join().returncode, 0)
        self.assertEqual([path.name for path in self.root.iterdir()], ["results-a"])
        self.assertEqual({path.name: path.read_text() for path in (self.root / "results-a").iterdir()},
                         {"durations.json": "1", "durations-features.json": "2", "programs.txt": "p", "asan.txt": "s",
                          "cache-all.txt": "cache", "inputs.json": "i", "failure-stage": "bar\nreal\n"})

    def test_joins_three_parts(self):
        self.write("results-a-pieces", "durations.json", "3")
        self.write("results-a-pieces", "failure-stage", "pieces\n")
        self.write("results-a-pieces", "real.txt", "r")
        self.assertEqual(self.join("features", "pieces").returncode, 0)
        self.assertEqual({path.name: path.read_text() for path in (self.root / "results-a").iterdir()},
                         {"durations.json": "1", "durations-features.json": "2", "durations-pieces.json": "3", "programs.txt": "p",
                          "asan.txt": "s", "real.txt": "r", "inputs.json": "i", "failure-stage": "bar\nreal\npieces\n"})

    def test_a_part_of_one_system_is_asked_of_its_hosts_alone(self):
        for name in ("results-x-windows", "results-x-windows-features", "results-x-windows-real"):
            self.write(name, f"{name}.txt", "r")
        self.assertEqual(self.join("features", windows="real").returncode, 0)
        self.assertEqual(len(list((self.root / "results-x-windows").iterdir())), 3)
        self.write("results-x-windows-features", "asan.txt", "s")
        proc = self.join("features", windows="real")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("no results-x-windows-real", proc.stderr)
        self.assertNotIn("results-a-real", proc.stderr)

    def test_refuses_a_lost_third_part(self):
        self.write("results-a-pieces", "real.txt", "r")
        self.write("results-b", "programs.txt", "p")
        self.write("results-b-features", "asan.txt", "s")
        proc = self.join("features", "pieces")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("no results-b-pieces", proc.stderr)
        self.assertEqual({path.name for path in self.root.iterdir()}, {"results-a", "results-b"})

    def test_refuses_a_part_that_every_host_lost(self):
        proc = self.join("features", "pieces")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("no results-a-pieces", proc.stderr)

    def test_refuses_a_lost_part(self):
        self.write("results-b", "programs.txt", "p")
        self.write("results-c-features", "asan.txt", "s")
        proc = self.join()
        self.assertEqual(proc.returncode, 1)
        self.assertIn("no results-b-features", proc.stderr)
        self.assertIn("no results-c\n", proc.stderr)
        self.assertEqual({path.name for path in self.root.iterdir()}, {"results-a", "results-b", "results-c"})

    def test_refuses_parts_that_disagree(self):
        self.write("results-a-features", "programs.txt", "other")
        proc = self.join()
        self.assertEqual(proc.returncode, 1)
        self.assertIn("different programs.txt", proc.stderr)


if __name__ == "__main__":
    unittest.main()
