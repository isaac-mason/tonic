#!/usr/bin/env python3
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

GITHUB = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(GITHUB / "scripts"))
sys.dont_write_bytecode = True
import landing

CHECK = ".github/workflows/check.yml"
MACS = ".github/workflows/macs.yml"
TABLE = (GITHUB / "reach.txt").read_text()
SCRIPTS = (GITHUB / "scripts/test-host.sh").read_text()
GH = """#!/usr/bin/env python3
import os, sys
name = "runs" if "/check.yml/runs?" in sys.argv[-1] else "macs-runs" if "/macs.yml/runs?" in sys.argv[-1] else "jobs-" + sys.argv[-1].split("/runs/")[1].split("/")[0]
print(open(os.path.join(os.environ["FAKE"], name)).read())
"""


class Reach(unittest.TestCase):
    def reach(self, path, table=TABLE):
        return landing.reach([path], table, SCRIPTS)[path][0]

    def test_paths(self):
        for path in (".github/workflows/check.yml", ".github/reach.txt", ".github/scripts/test-host.sh", ".github/actions/test-host/action.yml",
                     "tests/host.sh", "tests/rows.sh", "bootstrap", "cross", "pins", "CMakeLists.txt", "src/host_target.cpp", ".github/tests/provenance.py", "tests/new.sh", "new",
                     "src/driver.cpp", "src/cache.cpp", "src/new.cpp", "src/pieces/cxx.cpp", "lib/libc/x", "tools/pieces/x.txt", "update",
                     "cmake/tonic.cmake", "tests/shared-cxx.sh", "tests/shared-cxx/main.cpp", "tests/update-builtins.sh",
                     "version", "README.md", ".github/tests/landing.py", "tests/version.sh"):
            self.assertEqual(self.reach(path), set(), path)
        self.assertEqual(self.reach("tests/driver-options.sh"), {"frontend"})

    def test_scripts_run_in_their_phase(self):
        for name in ("tsan", "determinism", "programs", "cxx", "build-systems", "real"):
            script = name + "/run" if name in ("build-systems", "real") else name
            self.assertEqual(self.reach(f"tests/{script}.sh"), {name}, script)

    def test_stage_2_scripts_add_no_phases(self):
        for path in ("tests/plugin.sh", "tests/bar.sh"):
            self.assertEqual(self.reach(path), set(), path)

    def test_rows(self):
        for line in ("src/x.cpp | cx", "src/x.cpp | bar", "src/x.cpp", " | cxx", "src/x.cpp | ", "src/x.cpp | cxx | mac",
                     "src/x.cpp | cxx | x86_64-macos | x", "leaves mac | cxx", "leaves x86_64-macos | cx", "leaves x86_64-macos | most", "leaves x86_64-macos",
                     "src/x.cpp | most cxx", "src/x.cpp | most whole", "src/x.cpp | most", "src/x.cpp | whole", "src/x.cpp | -"):
            with self.assertRaises(SystemExit):
                self.reach("src/x.cpp", line + "\n")

    def test_every_row_names_a_tracked_path(self):
        tracked = subprocess.run(["git", "ls-files"], cwd=GITHUB.parent, check=True, stdout=subprocess.PIPE, text=True).stdout.split("\n")
        known, _ = landing.phases_of_scripts(SCRIPTS)
        for pattern, *_ in landing.table_of(TABLE, known)[0]:
            self.assertTrue(landing.fnmatch.filter(tracked, pattern), pattern)

    def test_only_the_intel_mac_leaves_phases_and_only_ones_its_twin_runs(self):
        known, _ = landing.phases_of_scripts(SCRIPTS)
        _, leaves = landing.table_of(TABLE, known)
        self.assertEqual(set(leaves), {"x86_64-macos"})
        for phase in leaves["x86_64-macos"]:
            jobs = landing.jobs_of_hosts([({phase}, set())], leaves)
            self.assertEqual(jobs["x86_64-macos"], ["short"])
            for host in set(jobs) - {"x86_64-macos"}:
                self.assertIn(phase, " ".join(jobs[host]).split())

    def test_every_phase_is_one_the_host_script_takes(self):
        known, _ = landing.phases_of_scripts(SCRIPTS)
        self.assertLessEqual({"frontend", "cxx", "pieces", "real", "programs"}, known)
        self.assertEqual(known & landing.LATER, set())
        self.assertEqual(sorted(phase for job in landing.JOBS for phase in job), sorted(known))

    def test_the_short_test_is_left_out_only_when_its_scripts_run_anyway(self):
        short = set(re.findall(r"\btests/[\w./-]+", re.search(r"^phase_short\(\) \{\n(.*?)^\}", SCRIPTS, re.MULTILINE | re.DOTALL)[1]))
        _, reached = landing.phases_of_scripts(SCRIPTS)
        self.assertLessEqual(short, {script for script, phases in reached.items() if phases & landing.SHORT})
        self.assertNotIn("short", landing.jobs_of(landing.SHORT))
        for phase in landing.SHORT:
            self.assertIn("short", landing.jobs_of(landing.SHORT - {phase}))


class Command(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name).resolve()
        self.repo = self.work / "repo"
        for name in ("reach.txt", *(f"scripts/{path.name}" for path in (GITHUB / "scripts").iterdir() if path.is_file())):
            self.write(f".github/{name}", (GITHUB / name).read_bytes())
        for name in ("README.md", "src/driver.cpp", "tests/driver-options.sh"):
            self.write(name, b"a line that git can follow\n" * 20)
        self.git("init", "-qb", "main")
        self.commit()
        self.git("checkout", "-qb", "change")
        fake = self.work / "gh"
        fake.write_text(GH)
        fake.chmod(0o755)

    def write(self, name, data):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def git(self, *arguments):
        subprocess.run(["git", "-c", "user.name=Test", "-c", "user.email=test@example.org", *arguments], cwd=self.repo, check=True)

    def commit(self):
        self.git("add", "-A")
        self.git("commit", "-qm", "fixture")

    def run_script(self, *arguments):
        return subprocess.run([sys.executable, "-B", self.repo / ".github/scripts/landing.py", *arguments], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, env=dict(os.environ, FAKE=str(self.work), GITHUB_REPOSITORY="owner/tonic",
                                                                            PATH=f"{self.work}{os.pathsep}{os.environ['PATH']}"))

    def planned(self):
        self.commit()
        output = self.work / "output"
        output.unlink(missing_ok=True)
        proc = self.run_script("plan", "main", output)
        self.assertEqual(proc.returncode, 0, proc.stdout)
        found = dict(line.split("=", 1) for line in output.read_text().splitlines())
        self.assertEqual(set(found), {"jobs"})
        jobs = json.loads(found["jobs"])
        self.assertEqual(set(jobs), set(landing.BUILDERS))
        self.intel = jobs.pop("x86_64-macos")
        common = jobs["aarch64-macos"]
        fewer = [job.replace(" upstream-driver", "") for job in common if job != "upstream-driver"]
        for host, phases in jobs.items():
            self.assertEqual(fewer if host.endswith("-windows") else common, phases)
        return common

    def test_plan(self):
        self.write("README.md", b"new")
        self.assertEqual(self.planned(), ["short"])
        self.write("tests/cmake-checks.sh", b"new")
        self.assertEqual(self.planned(), ["short", "cmake-ar"])
        self.assertEqual(self.intel, ["short"])
        self.write("tests/upstream/tools/x", b"new")
        self.assertEqual(self.planned(), ["short", "upstream-driver", "cmake-ar", "cache-programs"])
        self.write("tests/macos-unwind.sh", b"new")
        self.planned()
        self.assertEqual(self.intel, ["short", "frontend"])

    def assert_short_plan(self, path):
        self.write(path, b"new")
        self.assertEqual(self.planned(), ["short"])
        self.assertEqual(self.intel, ["short"])

    def test_compiler_change(self):
        self.assert_short_plan("src/driver.cpp")

    def test_workflow_change(self):
        self.assert_short_plan(CHECK)

    def test_unknown_path(self):
        self.assert_short_plan("unknown")

    def test_a_renamed_or_deleted_file_counts_by_its_old_name(self):
        (self.repo / "tests/driver-options.sh").rename(self.repo / "README.md")
        self.assertEqual(self.planned(), ["short", "frontend"])

    def test_refuses_a_branch_behind_main(self):
        self.write("README.md", b"new")
        self.commit()
        self.git("checkout", "-q", "main")
        self.write("src/driver.cpp", b"new")
        self.commit()
        self.git("checkout", "-q", "change")
        proc = self.run_script("plan", "main", self.work / "output")
        self.assertIn("main has moved", proc.stdout)
        self.assertNotEqual(proc.returncode, 0)

    def test_refuses_an_empty_change(self):
        proc = self.run_script("plan", "main", self.work / "output")
        self.assertIn("changes nothing", proc.stdout)
        self.assertNotEqual(proc.returncode, 0)

    def rows(self, first, path, runs, tested=()):
        rows = []
        for number, (status, conclusion, jobs, *attempt) in enumerate(runs, 1):
            rows.append({"id": first + number, "run_number": number, "path": path, "display_title": f"macs {tested[number - 1] if tested else 101}", "head_sha": "a" * 40, "status": status, "conclusion": conclusion, "run_attempt": attempt[0] if attempt else 1})
            pages = [[{"runner_id": runner, "conclusion": result}] for runner, result in jobs]
            (self.work / f"jobs-{first + number}").write_text("\n".join(json.dumps({"jobs": page}) for page in pages or [[]]))
        return json.dumps({"workflow_runs": rows})

    def gate(self, repairs, *runs, macs=(), tested=()):
        (self.work / "runs").write_text(self.rows(100, CHECK, runs))
        (self.work / "macs-runs").write_text(self.rows(200, MACS, macs, tested))
        proc = self.run_script("gate", repairs)
        return proc.returncode == 0, proc.stdout

    def test_gate(self):
        green, red = ("completed", "success", ()), ("completed", "failure", ())
        replaced, stopped = ("completed", "cancelled", ()), ("completed", "cancelled", ((5, "success"), (6, "cancelled")))
        waiting = ("queued", None, ((0, None),))
        going, failing = ("in_progress", None, ((5, "success"), (6, None))), ("in_progress", None, ((5, "failure"), (6, None)))
        again, green_again = ("in_progress", None, ((5, "success"), (6, None)), 2), ("completed", "success", (), 2)
        timed_out = ("completed", "timed_out", ())
        for repairs, runs, passes, message in (
                ("", [green], True, "main is green in run 101"),
                ("", [red, green], True, "main is green in run 102"),
                ("", [red], False, "main is red in run 101"),
                ("", [green, red], False, "main is red in run 102"),
                ("102", [green, red], True, "repairs run 102"),
                ("101", [red, red], False, "main is red in run 102"),
                ("101", [red, green], False, "there is no red run to repair"),
                ("101", [green], False, "there is no red run to repair"),
                ("", [green, timed_out], False, "main is red in run 102"),
                ("", [green, replaced], True, "main is green in run 101"),
                ("", [red, replaced], False, "main is red in run 101"),
                ("", [green, stopped], False, "main is red in run 102"),
                ("", [green, going, waiting], True, "main is green in run 101"),
                ("", [red, going], False, "main is red in run 101"),
                ("", [green, failing, waiting], False, "main is red in run 102"),
                ("", [green, again], False, "main is red in run 102"),
                ("102", [green, again], True, "repairs run 102"),
                ("", [red, green_again], True, "main is green in run 102"),
                ("", [going], False, "no finished long run"),
                ("", [], False, "no finished long run")):
            with self.subTest(repairs=repairs, runs=runs):
                passed, output = self.gate(repairs, *runs)
                self.assertEqual(passed, passes, output)
                self.assertIn(message, output)
        skipped = ("completed", "skipped", ())
        for repairs, long, macs, passes, message, *tested in (
                ("", green, [green], True, "main is green in run 102"),
                ("", green, [red], False, "main is red in run 201"),
                ("201", green, [red], True, "repairs run 201"),
                ("", green, [red, skipped], False, "main is red in run 201"),
                ("", green, [red, waiting, replaced], False, "main is red in run 201"),
                ("", green, [red, green], True, "main is green in run 102"),
                ("201", green, [red, green], False, "there is no red run to repair"),
                ("", green, [red, green], False, "main is red in run 201", 102, 101),
                ("", green, [red, green], True, "main is green in run 102", 101, 102),
                ("", green, [red, green], True, "main is green in run 102", 101, 101),
                ("", green, [green, red], True, "main is green in run 102", 101, 9999),
                ("", red, [red], False, "main is red in run 101:"),
                ("201", red, [red], False, "main is red in run 101:"),
                ("", skipped, [], False, "main is red in run 101:"),
                ("101", red, [red], True, "repairs run 101"),
                ("201", red, [green], False, "main is red in run 101:"),
                ("", green, [failing], False, "main is red in run 201")):
            with self.subTest(repairs=repairs, long=long, macs=macs):
                passed, output = self.gate(repairs, *([long] if long is not green else [green, green]), macs=macs, tested=tested)
                self.assertEqual(passed, passes, output)
                self.assertIn(message, output)


if __name__ == "__main__":
    unittest.main()
