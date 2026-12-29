#!/usr/bin/env python3
import re
import subprocess
import tempfile
import unittest
from pathlib import Path, PurePosixPath
from posixpath import normpath

ROOT = Path(__file__).resolve().parents[2]
STARTS = (".github/workflows/", ".github/actions/", ".github/scripts/")
NAME = re.compile(r"[\w.${}()\[\]/\"'-]*[\w-]\.(?:sh|py)\b")
IMPORT = re.compile(r"^\s*(?:from|import) (\w+)", re.M)
EXEMPT = {
    "tests/android-stubs.py": "./update --check android runs it, and host.yml runs ./update --check",
    "tests/bar/classify.py": "explains a changed object by hand, and needs the tonic from before the change",
    "tests/rc/oracle.sh": "compares rc with a resinator that someone built by hand",
    "tests/targets/vm.py": "tests/targets.py imports it",
    "tests/upstream/compiler-rt/lit.cfg.py": "lit, which tests/upstream/run.sh runs, reads it from its folder",
    "tests/upstream/driver/format.py": "tests/upstream/driver/lit.cfg.py imports it",
    "tests/upstream/driver/lit.cfg.py": "lit, which tests/upstream/driver/run.sh runs, reads it from its folder",
    "tests/upstream/libcxx/lit.cfg.py": "lit, which tests/upstream/run.sh runs, reads it from its folder",
}


def tracked(root):
    return subprocess.run(["git", "ls-files", "-co", "--exclude-standard"], cwd=root, check=True, stdout=subprocess.PIPE,
                          encoding="utf-8").stdout.split("\n")


def named(root, path, files):
    text = (root / path).read_text(encoding="utf-8", errors="replace")
    lines = [line for line in text.split("\n") if not line.lstrip().startswith("#")]
    folder = PurePosixPath(path).parent
    for word in NAME.findall("\n".join(lines)):
        name = re.sub(r"^.*[$})\"'](?:\w+)?[)}\"']*/", "", word).strip("\"'(){}")
        for found in (normpath(folder / name), normpath(name)):
            if found in files:
                yield found
    if path.endswith(".py"):
        for module in IMPORT.findall(text):
            yield normpath(folder / f"{module}.py")


def unreached(root):
    files = set(filter(None, tracked(root)))
    waiting = [path for path in files if path.startswith(STARTS)]
    reached = set(waiting)
    while waiting:
        for found in named(root, waiting.pop(), files):
            if found in files and found not in reached:
                reached.add(found)
                waiting.append(found)
    return sorted(path for path in files - reached if path.startswith("tests/") and path.endswith((".sh", ".py")))


class TestScripts(unittest.TestCase):
    def test_every_script_runs(self):
        self.assertIn("tests/host.sh", tracked(ROOT))
        found = unreached(ROOT)
        self.assertEqual(sorted(set(found) - set(EXEMPT)), [], "no workflow runs these, directly or through another script")
        self.assertEqual(sorted(set(EXEMPT) - set(found)), [], "these are exempt, but run or are gone")

    def test_a_script_that_nothing_runs_is_found(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for path, text in {
                ".github/workflows/check.yml": "run: tests/direct.sh\n# tests/comment.sh\n",
                ".github/scripts/host.sh": 'check tests/through.sh "$tonic"\n',
                ".github/tests/host.sh": "write_stub tests/stubbed.sh\n",
                "tests/direct.sh": '. "$(cd "$(dirname "$0")" && pwd)/common.sh"\npython3 "$here/nested/tool.py"\n',
                "tests/through.sh": 'sh "$repo/tests/nested/run.sh"\n',
                "tests/nested/run.sh": "",
                "tests/nested/tool.py": "from helper import work\n",
                "tests/nested/helper.py": "",
                "tests/common.sh": "",
                "tests/comment.sh": "sh tests/orphan.sh\n",
                "tests/orphan.sh": "",
                "tests/run.sh": "",
                "tests/stubbed.sh": "",
                "tests/data.txt": "",
            }.items():
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(text, encoding="utf-8")
            subprocess.run(["git", "init", "-q", root], check=True)
            self.assertEqual(unreached(root), ["tests/comment.sh", "tests/orphan.sh", "tests/run.sh", "tests/stubbed.sh"])


unittest.main()
