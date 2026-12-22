#!/usr/bin/env python3
import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "tests/coverage.py"


class Coverage(unittest.TestCase):
    def table(self, lines, status=1, only=""):
        with tempfile.TemporaryDirectory() as directory:
            for (host, results), text in lines.items():
                path = Path(directory, f"results-{host}", results)
                path.parent.mkdir(exist_ok=True)
                path.write_text(text, encoding="utf-8")
            result = subprocess.run([sys.executable, "-B", SCRIPT, directory, "--strict"], capture_output=True, text=True,
                                    env=dict(os.environ, ONLY_HOSTS=only))
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)
        return result.stdout

    def cell(self, text, feature, target):
        lines = [line.split(" | ") for line in text.splitlines()]
        header = next(line for line in lines if len(line) > 2 and target in line)
        return next(line for line in lines if line[0] == f"| {feature}")[header.index(target)]

    def test_a_program_counts_only_where_it_ran(self):
        text = self.table({("x86_64-linux", "program-runs.txt"): "x86_64-linux-musl hello passed\naarch64-linux-musl hello built\n"})
        self.assertEqual(self.cell(text, "C program", "x86_64-linux-musl"), "ran")
        self.assertEqual(self.cell(text, "C program", "aarch64-linux-musl"), "not tested")
        self.assertIn("- x86_64-linux: C program for x86_64-linux-gnu: not tested, and its own host must run it", text)
        self.assertIn("- aarch64-linux: no results", text)

    def test_a_program_only_built_on_its_own_host_is_a_problem(self):
        text = self.table({("x86_64-linux", "program-runs.txt"): "x86_64-linux-musl hello built\n"})
        self.assertIn("C program for x86_64-linux-musl: built, and its own host must run it", text)

    def test_failures_and_refusals_are_problems(self):
        text = self.table({("aarch64-macos", "asan.txt"): "aarch64-macos c failed(6)\naarch64-linux-musl c refused\n"})
        self.assertIn("AddressSanitizer, C for aarch64-macos: failed: failed(6)", text)
        self.assertIn("AddressSanitizer, C for aarch64-linux-musl: refused, and tests/features.txt does not say so", text)

    def complete(self):
        specification = importlib.util.spec_from_file_location("coverage_table", SCRIPT)
        coverage = importlib.util.module_from_spec(specification)
        specification.loader.exec_module(coverage)
        spelled = {name: version for version, name in coverage.OLDEST.items()}
        lines = {}
        for host in coverage.HOSTS:
            for _, results, pattern, required, refused, without in coverage.features():
                if results == coverage.LIMIT:
                    continue
                rows = lines.setdefault((host, results), [])
                for target in sorted(coverage.expand(required) | coverage.expand(refused)):
                    if without == host.split("-")[1]:
                        continue
                    word = "refused" if target in coverage.expand(refused) else \
                        "passed" if coverage.runs(host, target) else "built"
                    rows.append(f"{pattern.replace('*', spelled.get(target, target))} {word}")
        return {key: "\n".join(rows) + "\n" for key, rows in lines.items()}

    def test_everything_required_passes(self):
        text = self.table(self.complete(), 0)
        self.assertNotIn("## Problems", text)
        self.assertEqual(self.cell(text, "C++ exception across a shared library", "x86_64-macos"), "documented limit")

    def test_a_partial_run_checks_only_its_hosts_and_says_so(self):
        lines = {key: text for key, text in self.complete().items() if key[0] == "aarch64-windows"}
        self.assertIn("- x86_64-linux: no results", self.table(lines))
        self.assertIn("This is not a full test", self.table(lines, 0, "aarch64-windows"))
        self.assertIn("- x86_64-linux: no results", self.table(lines, 1, "aarch64-windows x86_64-linux"))

    def test_one_missing_line_fails(self):
        lines = self.complete()
        key = "aarch64-macos", "program-runs.txt"
        lines[key] = lines[key].replace("aarch64-macos use-library passed\n", "")
        text = self.table(lines)
        self.assertIn("- aarch64-macos: C program using a shared library for aarch64-macos: not tested", text)

    def test_digests_do_not_change_a_status(self):
        text = self.table({("x86_64-linux", "asan.txt"): "x86_64-linux-musl c passed " + "0" * 64 + "\n"})
        self.assertEqual(self.cell(text, "AddressSanitizer, C", "x86_64-linux-musl"), "ran")


unittest.main()
