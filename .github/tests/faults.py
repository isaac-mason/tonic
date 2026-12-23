#!/usr/bin/env python3
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / ".github/scripts"))
sys.dont_write_bytecode = True
from fault_groups import TABLE, groups, rows
from provenance import BUILDERS

CARRY = "tests/faults/carry.sh"
STAGE = """#!/bin/sh
if [ "$1" = --list ]; then printf 'lib\\n'; exit; fi
echo staged >> "$2/../staged"
rm -rf "$2/lib"
cp -R "$1/lib" "$2/lib"
"""
CMAKE = """#!/bin/sh
case $1 in
--build) mkdir -p ../build; cp ../source/src/main.cpp ../build/tonic; chmod +x ../build/tonic ;;
--install) cp ../build/tonic ../out/tonic; ln -s tonic ../out/ld.lld ;;
esac
"""
STATE = """status=0
out=$1
expect() {
    found=$(eval "$2" 2> /dev/null)
    [ "$found" = "$3" ] || { echo "$1=$found"; status=1; }
}
expect tool '"$out/ld.lld"' right
expect gone.h 'cat "$out/lib/gone.h"' right
expect kept.h 'cat "$out/lib/kept.h"' right
expect new.h 'cat "$out/lib/new.h"' ""
exit $status
"""
HOSTS = tuple(sorted(BUILDERS))


def table():
    return [line for line in TABLE.read_text(encoding="utf-8").splitlines() if line.strip() and not line.startswith("#")]


class Faults(unittest.TestCase):
    def test_every_row_has_a_patch(self):
        lines = table()
        named = [line.split("|")[0].strip() for line in lines]
        patches = sorted(path.stem for path in TABLE.parent.glob("*.patch"))
        self.assertEqual(sorted(named), patches)
        self.assertTrue({line.split("|")[1].strip() for line in lines} <= {"any", "linux", "macos", "windows", *HOSTS})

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

    def test_every_row_has_a_host(self):
        ran = {fault for host in HOSTS for _, fault in rows(host, [])}
        self.assertEqual(ran, {line.split("|")[0].strip() for line in table()})
        self.assertNotIn("linker-environment", [fault for _, fault in rows("x86_64-windows", [])])
        self.assertEqual([fault for _, fault in rows("x86_64-windows", ["linker-environment"])], ["linker-environment"])
        for host in ("x86_64-macos", "aarch64-macos"):
            self.assertIn("asan-ignorelist", [fault for _, fault in rows(host, [])])

    def test_unknown_names_fail(self):
        with self.assertRaises(SystemExit):
            rows(HOSTS[0], ["no-such-fault"])

    def carry(self, *patches, host=""):
        return subprocess.run(["sh", CARRY, ".", *patches], cwd=ROOT, capture_output=True, text=True, env=dict(os.environ, FAULT_HOST=host))

    def test_every_patch_reaches_the_installed_copy(self):
        patches, output = {}, ""
        for line in table():
            fault, host = (field.strip() for field in line.split("|")[:2])
            patches.setdefault(host, []).append(TABLE.parent / f"{fault}.patch")
        for host, paths in patches.items():
            result = self.carry(*paths, host=host)
            self.assertEqual((result.returncode, result.stderr), (0, ""))
            output += result.stdout
        self.assertIn("asan-ignorelist stage\n", output)
        self.assertIn("host-target build\n", output)

    def test_a_windows_file_reaches_only_windows(self):
        with tempfile.TemporaryDirectory() as directory:
            patch = Path(directory, "fault.patch")
            for name in ("src/linker_wrapper.c", "src/windows_strdup.cpp"):
                patch.write_text(f"diff --git a/{name} b/{name}\n", encoding="utf-8")
                for host, status in (("", 1), ("any", 1), ("macos", 1), ("windows", 0), ("x86_64-windows", 0)):
                    self.assertEqual(self.carry(patch, host=host).returncode, status, f"{name} on {host}")

    def test_a_file_the_runner_cannot_carry_fails(self):
        with tempfile.TemporaryDirectory() as directory:
            for name in ("bootstrap", "pins", "tools/profile.sh", "cmake/ProfileRuntime.cmake", "src/linker_wrapper.c", "lib/new.h"):
                patch = Path(directory, "fault.patch")
                patch.write_text(f"diff --git a/src/driver.cpp b/src/driver.cpp\ndiff --git a/{name} b/{name}\n", encoding="utf-8")
                result = self.carry(patch)
                self.assertEqual(result.returncode, 1, name)
                self.assertIn(f"fault.patch changes {name}, and", result.stderr)

    def test_the_staged_files_exist(self):
        listed = subprocess.run(["sh", "tools/stage-install.sh", "--list", "."], cwd=ROOT, check=True, capture_output=True, text=True)
        paths = listed.stdout.split()
        self.assertIn("tools/pieces", paths)
        self.assertEqual([path for path in paths if not (ROOT / path).exists()], [])

    def test_the_installed_copy_follows_each_patch(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            repository, work = root / "repository", root / "work"
            for name in ("run.sh", "carry.sh"):
                (repository / "tests/faults").mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / "tests/faults" / name, repository / "tests/faults")
            shutil.copy2(ROOT / "tests/host.sh", repository / "tests")
            files = {"src/main.cpp": "#!/bin/sh\necho right\n", "lib/kept.h": "right\n", "lib/gone.h": "right\n", "README.md": "right\n",
                     "tools/stage-install.sh": STAGE}
            for name, text in files.items():
                (repository / name).parent.mkdir(parents=True, exist_ok=True)
                (repository / name).write_text(text, encoding="utf-8")
            (root / "bin").mkdir()
            (root / "bin/cmake").write_text(CMAKE.replace("../", f"{work}/"), encoding="utf-8")
            (root / "bin/cmake").chmod(0o755)
            for name in ("installed", "llvm/llvm", "sources"):
                (root / name).mkdir(parents=True)
            shutil.copytree(repository / "lib", root / "installed/lib")
            (root / "installed/ld.lld").symlink_to("tonic")

            def git(*arguments):
                subprocess.run(["git", *arguments], cwd=repository, check=True, capture_output=True)

            def fault(name, path, text):
                target = repository / path
                old = target.read_text(encoding="utf-8") if target.exists() else None
                changed = [f"diff --git a/{path} b/{path}\n"]
                if text is None:
                    changed += ["deleted file mode 100644\n", f"--- a/{path}\n", "+++ /dev/null\n", "@@ -1 +0,0 @@\n", f"-{old}"]
                elif old is None:
                    changed += ["new file mode 100644\n", "--- /dev/null\n", f"+++ b/{path}\n", "@@ -0,0 +1 @@\n", f"+{text}"]
                else:
                    last = old.splitlines(keepends=True)[-1]
                    line = old.count("\n")
                    changed += [f"--- a/{path}\n", f"+++ b/{path}\n", f"@@ -{line} +{line} @@\n", f"-{last}", f"+{text}"]
                (repository / f"tests/faults/{name}.patch").write_text("".join(changed), encoding="utf-8")

            fault("binary", "src/main.cpp", "echo wrong\n")
            fault("removed", "lib/gone.h", None)
            fault("added", "lib/new.h", "wrong\n")
            fault("changed", "lib/kept.h", "wrong\n")
            fault("unknown", "README.md", "wrong\n")
            (repository / "tests/state.sh").write_text(STATE, encoding="utf-8")
            rows = (("binary", "tool=wrong"), ("removed", "gone.h="), ("added", "new.h=wrong"), ("changed", "kept.h=wrong"), ("unknown", "never"))
            (repository / "tests/faults/table.txt").write_text(
                "".join(f'{name} | any | sh tests/state.sh "$work/out" | {line}\n' for name, line in rows), encoding="utf-8")
            git("init", "-q")
            git("add", "-A")
            result = subprocess.run(["sh", "tests/faults/run.sh", root / "installed", root / "llvm/llvm", root / "sources", work],
                                    cwd=repository, capture_output=True, text=True,
                                    env=dict(os.environ, PATH=f"{root / 'bin'}{os.pathsep}{os.environ['PATH']}"))
            self.assertEqual(result.stdout.splitlines(), [
                *(f"{name} caught: {line}" for name, line in rows[:-1]),
                "unknown failed: carry: unknown.patch changes README.md, and tests/faults/run.sh does not know how that reaches the installed copy",
                "faults: 5 checked, 1 failed"], result.stderr)
            self.assertEqual((work / "staged").read_text(encoding="utf-8").count("staged"), 6)
            self.assertEqual(sorted(path.name for path in (work / "out/lib").iterdir()), ["gone.h", "kept.h"])

            copies = root / "copies"

            def copy(name, tool="echo right", **headers):
                for path, text in {"out/tonic": f"#!/bin/sh\n{tool}\n", "test-bin/cache-test": "",
                                   **{f"out/lib/{header}.h": text for header, text in headers.items()}}.items():
                    (copies / name / path).parent.mkdir(parents=True, exist_ok=True)
                    (copies / name / path).write_text(text, encoding="utf-8")
                (copies / name / "out/tonic").chmod(0o755)
                (copies / name / "out/ld.lld").symlink_to("tonic")

            copy("clean", kept="right\n", gone="right\n")
            copy("binary", "echo wrong")
            copy("removed", kept="right\n")
            copy("added", kept="right\n", gone="right\n", new="wrong\n")
            (copies / "changed").mkdir()
            (copies / "changed/log").write_text("no build\n", encoding="utf-8")
            result = subprocess.run(["sh", "tests/faults/run.sh", "--built", copies, work, "binary", "removed", "added", "changed"],
                                    cwd=repository, capture_output=True, text=True)
            self.assertEqual(result.stdout.splitlines(), [
                *(f"{name} caught: {line}" for name, line in rows[:3]),
                f"changed failed: the source does not build with the fault, see {work}/logs/changed.build",
                "faults: 4 checked, 1 failed"], result.stderr)
            self.assertEqual((work / "logs/changed.build").read_text(encoding="utf-8"), "no build\n")


unittest.main()
