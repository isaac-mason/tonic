#!/usr/bin/env python3
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

MOVE = Path(__file__).with_name("move.py")
TONIC = str(Path(sys.argv.pop()).resolve())
HOLD = "import sys, time; held = open(sys.argv[1]); print('held', flush=True); time.sleep(float(sys.argv[2]))"
HOLD_AND_MOVE = "import runpy, sys; held = open(sys.argv[1]); del sys.argv[:2]; runpy.run_path(sys.argv[0], run_name='__main__')"


class Move(unittest.TestCase):
    def setUp(self):
        self.work = Path(tempfile.mkdtemp()).resolve()
        # GitHub's own program may still hold the copy of tonic that a test ran.
        self.addCleanup(shutil.rmtree, self.work, ignore_errors=True)
        self.tree, self.moved = self.work / "install", self.work / "moved"
        (self.tree / "lib").mkdir(parents=True)
        self.file = self.tree / "lib" / "source.c"
        self.file.write_text("int value;\n")
        self.outside = self.work / "outside.c"
        self.outside.write_text("")
        self.program = []

    def move(self):
        return subprocess.run([sys.executable, "-B", *self.program, MOVE, self.tree, self.moved], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)

    def start(self, *command, **options):
        process = subprocess.Popen(command, stdout=subprocess.PIPE, **options)
        self.addCleanup(process.communicate)
        self.addCleanup(process.kill)
        process.stdout.read(1)
        return process

    def refused(self, message):
        result = self.move()
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn(message, result.stdout)
        self.assertTrue(self.file.is_file())

    def blocked_tonic(self, tonic=TONIC, **options):
        source = self.work / "long.c"
        source.write_text("int value;\n" * 100000)
        return self.start(tonic, "-cc1", "-E", str(source), **options)

    def test_moves_a_free_folder(self):
        result = self.move()
        self.assertEqual((result.returncode, result.stdout), (0, ""))
        self.assertTrue((self.moved / "lib/source.c").is_file())

    @unittest.skipUnless(os.name == "nt", "an open file blocks a move only on Windows")
    def test_waits_for_another_program(self):
        started = time.monotonic()
        self.start(sys.executable, "-c", HOLD, str(self.file), "3")
        result = self.move()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn(f"which holds {self.file}", result.stdout)
        self.assertRegex(result.stdout, "move: moved after [2-9] seconds")
        self.assertGreater(time.monotonic() - started, 2)
        self.assertTrue((self.moved / "lib/source.c").is_file())

    @unittest.skipUnless(os.name == "nt", "a program's folder blocks a move only on Windows")
    def test_waits_for_a_program_working_in_a_folder(self):
        self.start(sys.executable, "-c", HOLD, str(self.outside), "3", cwd=self.file.parent)
        result = self.move()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn(f"which holds {self.file.parent}\n", result.stdout)

    @unittest.skipUnless(os.name == "nt", "an open file blocks a move only on Windows")
    def test_refuses_when_tonic_holds_a_file(self):
        with open(self.file) as held:
            self.blocked_tonic(stdin=held)
        self.refused(f"{self.file} is held by {TONIC}")

    @unittest.skipUnless(os.name == "nt", "a program's folder blocks a move only on Windows")
    def test_refuses_when_tonic_works_in_the_folder(self):
        self.blocked_tonic(cwd=self.tree)
        self.refused(f"{self.tree} is held by {TONIC}")

    @unittest.skipUnless(os.name == "nt", "an open file blocks a move only on Windows")
    def test_waits_while_a_tonic_of_another_script_runs(self):
        self.blocked_tonic()
        self.start(sys.executable, "-c", HOLD, str(self.file), "3")
        result = self.move()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertRegex(result.stdout, "move: moved after [0-9]+ seconds")

    @unittest.skipUnless(os.name == "nt", "an open file blocks a move only on Windows")
    def test_refuses_while_a_tonic_beside_the_folder_runs(self):
        left = self.work / "left" / Path(TONIC).name
        left.parent.mkdir()
        shutil.copy2(TONIC, left)
        self.blocked_tonic(str(left))
        self.start(sys.executable, "-c", HOLD, str(self.file), "30")
        self.refused(f"{self.tree} cannot move while {left} runs")

    def test_replaces_a_free_file(self):
        self.tree, self.moved = self.file, self.outside
        result = self.move()
        self.assertEqual((result.returncode, result.stdout), (0, ""))
        self.assertEqual(self.outside.read_text(), "int value;\n")

    @unittest.skipUnless(os.name == "nt", "an open file blocks its replacement only on Windows")
    def test_waits_for_a_program_that_holds_the_replaced_file(self):
        self.start(sys.executable, "-c", HOLD, str(self.outside), "3")
        self.tree, self.moved = self.file, self.outside
        result = self.move()
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn(f"which holds {self.outside}\n", result.stdout)

    @unittest.skipUnless(os.name == "nt", "an open file blocks a move only on Windows")
    def test_refuses_when_nothing_names_the_holder(self):
        self.program = ["-c", HOLD_AND_MOVE, self.file]
        self.refused("nothing seen holding")


unittest.main()
