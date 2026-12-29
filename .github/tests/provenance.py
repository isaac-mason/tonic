#!/usr/bin/env python3
import base64
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
HOSTS = ["aarch64-macos", "x86_64-macos", "aarch64-linux", "x86_64-linux", "aarch64-windows", "x86_64-windows"]
TARGETS = ["aarch64-macos", "x86_64-macos", "aarch64-linux-musl", "x86_64-linux-musl", "aarch64-windows-gnu", "x86_64-windows-gnu"]
A, B = "sha256:" + "a" * 64, "sha256:" + "b" * 64
STAGE2 = ".github/workflows/stage2.yml"
SPEED = ".github/workflows/speed.yml"
CHECK = ".github/workflows/check.yml"
MACS = ".github/workflows/macs.yml"
TEST_HOST = ".github/workflows/test-host.yml"
STAGE1, CLANG = ".github/workflows/stage1.yml", ".github/workflows/clang.yml"
PRACTICE = ("--practice",)
VERSION = (REPO / "version").read_text().removesuffix("\n")
BUILT_LLVM = {
    "aarch64-macos": "llvm-aarch64-macos",
    "x86_64-macos": "llvm-cross-x86_64-macos",
    "aarch64-linux": "llvm-aarch64-linux",
    "x86_64-linux": "llvm-x86_64-linux",
    "aarch64-windows": "llvm-cross-aarch64-windows",
    "x86_64-windows": "llvm-cross-x86_64-windows",
}
GH = """#!/usr/bin/env python3
import os, sys
path = sys.argv[-1]
name = "long-runs" if "/check.yml/runs?" in path else "macs-runs" if "/macs.yml/runs?" in path else path.split("/runs/")[-1].partition("?")[0].replace("/", "-") if "GREEN" in os.environ else "zip" if path.endswith("/zip") else "found" if "/artifacts?name=" in path else \\
    "contents" if "/contents/pins?" in path else "artifacts" if "/artifacts?" in path else "run"
if name == "artifacts" and os.path.exists(os.path.join(os.environ["FAKE"], "artifacts-" + path.split("/")[-2])):
    name = "artifacts-" + path.split("/")[-2]
if name == "zip" and os.path.exists(os.path.join(os.environ["FAKE"], "zip-" + path.split("/")[-2])):
    name = "zip-" + path.split("/")[-2]
sys.stdout.buffer.write(open(os.path.join(os.environ["FAKE"], name), "rb").read())
"""


class Fixture(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.work = Path(self.directory.name).resolve()
        self.repo = self.work / "repo"
        shutil.copytree(REPO / ".github" / "scripts", self.repo / ".github" / "scripts",
                        ignore=shutil.ignore_patterns("__pycache__"))
        for name in ("package", "version", "LICENSE", "NOTICES", "README.md", "cmake/tonic.cmake"):
            (self.repo / name).parent.mkdir(exist_ok=True)
            shutil.copy2(REPO / name, self.repo / name)
        self.write("src/main.cpp", "main")
        self.write("lib/data", "data")
        self.write("tests/check.sh", "check")
        self.write("tests/cache.cpp", "cache")
        self.write(STAGE1, "stage1")
        self.write("update", "update")
        self.git("init", "-q")
        self.git("config", "user.name", "Test")
        self.git("config", "user.email", "test@example.org")
        self.sha = self.commit()
        self.fake = self.work / "fake"
        self.fake.mkdir()
        (self.fake / "gh").write_bytes(GH.encode())
        (self.fake / "gh").chmod(0o755)
        if os.name == "nt":
            subprocess.run(["gcc", "-x", "c", "-", "-o", self.fake / "gh.exe"], check=True, text=True, input="""
#include <process.h>
int main(int argc, char **argv) {
    return _spawnlp(_P_WAIT, "python", "python", "../fake/gh", argv[argc - 1], (char *)0);
}""")
        self.output = self.work / "output"
        self.env = dict(os.environ, PATH=f"{self.fake}{os.pathsep}{os.environ['PATH']}", FAKE=str(self.fake),
                        GITHUB_REPOSITORY="owner/tonic", GITHUB_REF_NAME="next", GITHUB_SHA=self.sha, GITHUB_RUN_ID="9001",
                        GITHUB_RUN_ATTEMPT="3", GITHUB_OUTPUT=str(self.output),
                        GITHUB_STEP_SUMMARY=str(self.work / "summary"), TONIC_BUILD=str(self.repo / "build"))
        self.env.pop("GITHUB_ACTIONS", None)

    def write(self, name, text):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def git(self, *arguments):
        return subprocess.run(["git", *arguments], cwd=self.repo, check=True, stdout=subprocess.PIPE,
                              text=True).stdout.strip()

    def commit(self):
        self.git("add", "-A")
        self.git("commit", "-qm", "fixture", "--allow-empty")
        return self.git("rev-parse", "HEAD")

    def run_script(self, *command, **env):
        if command[0] == "bash" and os.name == "nt":
            command = (shutil.which("bash"), *command[1:])
        return subprocess.run([str(item) for item in command], cwd=self.repo, env=dict(self.env, **env),
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def python(self, script, *arguments, **env):
        return self.run_script(sys.executable, "-B", self.repo / ".github/scripts" / script, *arguments, **env)

    def accept(self, proc):
        self.assertEqual(proc.returncode, 0, proc.stdout)

    def warned(self, proc, head):
        for text in (proc.stdout, (self.work / "summary").read_text()):
            self.assertIn("lib comes from another commit", text)
            self.assertIn(f"lib from stage 1 at {self.sha} and tonic from {head}", text)

    def reject(self, proc, message):
        self.assertNotEqual(proc.returncode, 0, f"accepted: {message}")
        self.assertIn(message, proc.stdout)


class ProducerRun(Fixture):
    def verify(self, producer=STAGE1, names=("tonic-aarch64-macos",), run=None, artifact=None, options=(),
               llvm=("llvm-aarch64-macos",), older=(), **env):
        (self.fake / "run").write_text(json.dumps(dict(
            {"id": 123, "path": producer, "head_sha": self.sha, "status": "completed", "conclusion": "success"},
            **(run or {}))))
        entries = [dict({"id": 10 + index, "name": name, "expired": False, "digest": A}, **(artifact or {}))
                   for index, name in enumerate(names)]
        if producer == STAGE1:
            entries += [{"id": 20 + index, "name": name, "expired": False, "digest": B} for index, name in enumerate(llvm)]
        entries += older
        pages = [{"artifacts": entries[:1]}, {"artifacts": entries[1:]}]
        (self.fake / "artifacts").write_text("\n".join(json.dumps(page) for page in pages))
        return self.python("provenance.py", *options, "verify-run", "123", producer, self.work / "seed.json",
                           *names, **env)

    def test_accepts_a_seed_at_this_revision(self):
        self.accept(self.verify())
        seed = json.loads((self.work / "seed.json").read_text())
        self.assertEqual((seed["head_sha"], seed["artifacts"]), (self.sha, {"tonic-aarch64-macos": A, "llvm-aarch64-macos": B}))

    def test_accepts_a_seed_whose_test_jobs_failed(self):
        self.accept(self.verify(run={"conclusion": "failure"}))

    def test_rejects_an_unusable_seed(self):
        self.reject(self.verify(run={"id": 124}), "run id is 124")
        self.reject(self.verify(run={"path": ".github/workflows/check.yml"}), "check.yml")
        self.reject(self.verify(run={"status": "in_progress", "conclusion": None}), "not completed")
        self.reject(self.verify(run={"head_sha": "main"}), "has revision")
        self.reject(self.verify(artifact={"expired": True}), "is expired")
        self.reject(self.verify(artifact={"digest": "bad"}), "has no digest")
        self.reject(self.verify(artifact={"name": "other"}), "has no artifact")

    def test_takes_the_newest_artifact_of_a_name(self):
        name = "tonic-aarch64-macos"
        self.accept(self.verify(older=[{"id": 5, "name": name, "expired": False, "digest": B}]))
        self.assertEqual(json.loads((self.work / "seed.json").read_text())["artifacts"][name], A)
        self.reject(self.verify(artifact={"expired": True}, older=[{"id": 5, "name": name, "expired": False, "digest": B}]), "is expired")

    def test_fetches_the_newest_artifact_of_each_name(self):
        entries = []
        for number, name, text in ((1, "results-one", "old"), (2, "results-two", "only"), (3, "results-one", "new"), (4, "tonic-one", "tonic")):
            with zipfile.ZipFile(self.fake / f"zip-{number}", "w") as archive:
                archive.writestr("text", text)
            value = "sha256:" + hashlib.sha256((self.fake / f"zip-{number}").read_bytes()).hexdigest()
            entries.append({"id": number, "name": name, "expired": False, "digest": value})

        def fetch(name, listed):
            (self.fake / "artifacts").write_text("\n".join(json.dumps({"artifacts": page}) for page in (listed[:1], listed[1:])))
            shutil.rmtree(self.work / "fetched", ignore_errors=True)
            return self.python("provenance.py", "fetch", "123", name, self.work / "fetched")

        for listed in (entries, entries[::-1]):
            self.accept(fetch("results-*", listed))
            found = {path.relative_to(self.work / "fetched").as_posix(): path.read_text()
                     for path in (self.work / "fetched").rglob("*") if path.is_file()}
            self.assertEqual(found, {"results-one/text": "new", "results-two/text": "only"})
            self.accept(fetch("results-one", listed))
            self.assertEqual((self.work / "fetched/text").read_text(), "new")
        self.reject(fetch("other", entries), "has no artifact other")
        self.reject(fetch("other-*", entries), "has no artifact other-*")
        entries[2]["expired"] = True
        self.reject(fetch("results-*", entries), "results-one of run 123 is expired")
        entries[2].update(expired=False, digest=A)
        self.reject(fetch("results-*", entries), f"recorded {A}")

    def test_release_refuses_a_seed_that_reused_llvm(self):
        stage1 = (REPO / ".github/workflows/build.yml").read_text()
        built = {f"llvm-{host}" for host in re.findall(r"\{ host: ([\w-]+)", stage1)}
        crossed = {f"llvm-cross-{host}" for host in re.findall(r"cross: ([\w-]+)", stage1)}
        self.assertEqual(built | crossed, set(BUILT_LLVM.values()))
        for builder, llvm in BUILT_LLVM.items():
            with self.subTest(builder):
                names = (f"tonic-{builder}",)
                self.accept(self.verify(names=names, llvm=(llvm,)))
                others = tuple(name for name in BUILT_LLVM.values() if name != llvm)
                self.reject(self.verify(names=names, llvm=others), f"has no artifact {llvm}")
                self.accept(self.verify(names=names, llvm=(), options=PRACTICE))
        self.reject(self.verify(names=("tonic-other",)), "tonic-other is not a stage 1 compiler")

    def test_seed_from_another_commit_needs_identical_inputs(self):
        self.write("tests/check.sh", "changed")
        self.write("update", "changed")
        self.accept(self.verify(GITHUB_SHA=self.commit()))
        for name in ("src/main.cpp", "lib/data", "tests/cache.cpp", "README.md", STAGE1, ".github/workflows/machine.yml", "brand/new"):
            with self.subTest(name):
                self.write(name, "changed")
                self.reject(self.verify(GITHUB_SHA=self.commit()), f"stage 1 input differs: {name}")
                self.git("reset", "-q", "--hard", self.sha)
        (self.repo / "src/main.cpp").chmod(0o755)
        self.reject(self.verify(GITHUB_SHA=self.commit()), "stage 1 input differs: src/main.cpp")
        self.git("reset", "-q", "--hard", self.sha)
        self.git("rm", "-q", "lib/data")
        self.reject(self.verify(GITHUB_SHA=self.commit()), "stage 1 input differs: lib/data")

    def test_fetches_a_seed_commit_missing_from_a_shallow_checkout(self):
        self.write("tests/check.sh", "changed")
        head = self.commit()
        self.git("config", "uploadpack.allowAnySHA1InWant", "true")
        origin = self.work / "origin"
        self.repo.rename(origin)
        subprocess.run(["git", "clone", "-q", "--depth", "1", origin.as_uri(), self.repo], check=True)
        self.accept(self.verify(GITHUB_SHA=head))

    def test_practice_accepts_an_unfinished_seed_from_another_commit(self):
        running = {"status": "in_progress", "conclusion": None}
        self.reject(self.verify(run=running), "not completed")
        self.accept(self.verify(run=running, options=PRACTICE))
        queued = {"status": "queued", "conclusion": None}
        self.reject(self.verify(run=queued), "not completed")
        self.accept(self.verify(run=queued, options=PRACTICE))
        self.write("src/main.cpp", "changed")
        head = self.commit()
        self.reject(self.verify(run=running, options=(), GITHUB_SHA=head), "not completed")
        self.reject(self.verify(GITHUB_SHA=head), "stage 1 input differs: src/main.cpp")
        proc = self.verify(run=running, options=PRACTICE, GITHUB_SHA=head)
        self.accept(proc)
        self.assertIn("stage 1 input differs: src/main.cpp", proc.stdout)
        self.warned(proc, head)
        seed = json.loads((self.work / "seed.json").read_text())
        digest = self.python("stage1_inputs.py", "digest", self.sha).stdout.strip()
        self.assertEqual((seed["practice"], seed["head_sha"], seed["inputs"]), (True, self.sha, digest))
        self.reject(self.python("provenance.py", "write-raw", "aarch64-macos", self.work / "seed.json", "raw.json"),
                    "practice build")

    def test_practice_does_not_warn_about_identical_inputs(self):
        self.write("tests/check.sh", "changed")
        proc = self.verify(options=PRACTICE, GITHUB_SHA=self.commit())
        self.accept(proc)
        self.assertNotIn("::warning", proc.stdout)
        self.assertFalse((self.work / "summary").exists())

    def test_practice_records_llvm_only_when_it_matches(self):
        for name, pins, llvm, kept in (("tests/check.sh", "changed", ("llvm-aarch64-macos",), True),
                                       ("tests/check.sh", "changed again", (), False),
                                       ("pins", "llvm_commit=other", ("llvm-aarch64-macos",), False)):
            with self.subTest(name, llvm=llvm):
                self.write(name, pins)
                self.accept(self.verify(options=PRACTICE, llvm=llvm, GITHUB_SHA=self.commit()))
                seed = json.loads((self.work / "seed.json").read_text())
                self.assertEqual("llvm-aarch64-macos" in seed["artifacts"], kept)
                self.accept(self.python("provenance.py", *PRACTICE, "write-raw", "aarch64-macos", self.work / "seed.json",
                                        self.work / "raw.json", GITHUB_SHA=self.git("rev-parse", "HEAD")))
                self.assertEqual(json.loads((self.work / "raw.json").read_text())["seed"]["artifacts"], seed["artifacts"])
                self.accept(self.python("provenance.py", *PRACTICE, "check-raw", "aarch64-macos", self.work / "raw.json",
                                        GITHUB_SHA=self.git("rev-parse", "HEAD")))

    def test_practice_needs_every_artifact(self):
        for changes, message in ((dict(run={"path": ".github/workflows/check.yml"}), "check.yml"),
                                 (dict(run={"status": "waiting"}), "not completed"),
                                 (dict(run={"status": "queued"}, artifact={"name": "other"}), "has no artifact"),
                                 (dict(artifact={"name": "other"}), "has no artifact"),
                                 (dict(artifact={"expired": True}), "is expired"),
                                 (dict(artifact={"digest": None}), "has no digest"),
                                 (dict(producer=CLANG, run={"status": "in_progress"}), "not completed"),
                                 (dict(producer=CLANG, run={"status": "queued"}), "not completed"),
                                 (dict(producer=CLANG, run={"conclusion": "cancelled"}), "not successful")):
            self.reject(self.verify(options=PRACTICE, **changes), message)

    def test_reference_run_may_be_at_any_revision_but_must_pass(self):
        names = ("clang-aarch64-macos", "clang-x86_64-macos")
        other = {"head_sha": "f" * 40}
        self.accept(self.verify(CLANG, names, run=other))
        self.reject(self.verify(CLANG, names, run=dict(other, conclusion="failure")), "not successful")
        self.reject(self.verify(CLANG, names, run=other, artifact={"expired": True}), "is expired")

    def test_practice_accepts_the_artifacts_of_a_failed_reference_run(self):
        names = ("clang-aarch64-macos", "clang-x86_64-macos")
        script = ("bash", ".github/scripts/verify-reference.sh", "x86_64-macos", self.work / "reference.json")
        self.accept(self.verify(CLANG, names, run={"conclusion": "failure"}, options=PRACTICE))
        self.reject(self.run_script(*script, CLANG_RUN_ID="123", WINDOWS_CLANG_RUN_ID="123"), "not successful")
        self.accept(self.run_script(*script, CLANG_RUN_ID="123", WINDOWS_CLANG_RUN_ID="123", PRACTICE="--practice"))
        self.reject(self.verify(CLANG, names, run={"conclusion": "failure"}, options=PRACTICE, artifact={"expired": True}),
                    "is expired")

    def test_reference_per_host(self):
        for host, producer, name in (("x86_64-macos", CLANG, "clang-aarch64-macos clang-x86_64-macos"),
                                     ("x86_64-windows", ".github/workflows/clang-windows.yml", "clang-x86_64-windows")):
            self.accept(self.verify(producer, name.split()))
            output = self.work / host
            self.accept(self.run_script("bash", ".github/scripts/verify-reference.sh", host, output,
                                        CLANG_RUN_ID="123", WINDOWS_CLANG_RUN_ID="123"))
            self.assertEqual(sorted(json.loads(output.read_text())["artifacts"]), name.split())
        self.accept(self.run_script("bash", ".github/scripts/verify-reference.sh", "x86_64-linux", "none"))
        self.reject(self.run_script("bash", ".github/scripts/verify-reference.sh", "x86_64-freebsd", "none"), "unknown host")


class Speed(Fixture):
    def setUp(self):
        super().setUp()
        self.workflow = (REPO / SPEED).read_text()
        self.step = self.workflow.split("        run: |\n", 1)[1].split("\n      - name:", 1)[0]
        self.write("tests/real/run.sh", '#!/bin/sh\ntest -f "$1"\n')
        (self.repo / "tests/real/run.sh").chmod(0o755)

    def package(self, host, number, practice=False, missing=False):
        suffix = "-practice" if practice else ""
        name = f"tonic-{host}"
        root = f"{name}-{VERSION}{suffix}"
        windows = host.endswith("-windows")
        exe = "tonic.exe" if windows else "tonic"
        packed = self.work / (root + (".zip" if windows else ".tar.xz"))
        compiler = self.work / root / ("other" if missing else exe)
        compiler.parent.mkdir(exist_ok=True)
        compiler.write_text(host)
        shutil.make_archive(str(self.work / root), "zip" if windows else "xztar", self.work, root)
        artifact = self.fake / f"zip-{number}"
        with zipfile.ZipFile(artifact, "w") as archive:
            archive.write(packed, packed.name)
            archive.writestr(f"{name}{suffix}.build.json", "{}")
        return {"name": ("practice-" if practice else "") + name, "id": number, "expired": False,
                "digest": "sha256:" + hashlib.sha256(artifact.read_bytes()).hexdigest()}

    def fetch(self, host, new, old):
        for run, entries in ((123, new), (456, old)):
            (self.fake / f"artifacts-{run}").write_text(json.dumps({"artifacts": entries}))
        for side in ("new", "old"):
            shutil.rmtree(self.repo / side, ignore_errors=True)
        self.output.write_text("")
        return self.run_script("bash", "-e", "-c", self.step, HOST=host, RUN_ID="123", BASELINE_RUN_ID="456",
                               GITHUB_ENV=str(self.output))

    def test_packages(self):
        self.assertCountEqual(re.findall(r"\{ host: ([\w-]+),", self.workflow), HOSTS)
        self.assertIn('RUN_ID: ${{ inputs.run-id }}', self.workflow)
        self.assertIn('BASELINE_RUN_ID: ${{ inputs.baseline-run-id }}', self.workflow)
        self.assertIn('name: speed (${{ matrix.host }})', self.workflow)
        self.assertIn('name: speed-${{ matrix.host }}', self.workflow)
        self.assertIn('path: results/speed-${{ matrix.host }}.json', self.workflow)
        for host in HOSTS:
            with self.subTest(host=host):
                release = self.package(host, 1)
                practice = self.package(host, 2, practice=True)
                self.accept(self.fetch(host, [release], [practice]))
                exe = "tonic.exe" if host.endswith("-windows") else "tonic"
                self.assertEqual(self.output.read_text().splitlines(), [
                    f"NEW=new/tree/tonic-{host}-{VERSION}/{exe}", f"OLD=old/tree/tonic-{host}-{VERSION}-practice/{exe}"])
                self.assertTrue((self.repo / f"new/tonic-{host}.build.json").is_file())
                self.assertTrue((self.repo / f"old/tonic-{host}-practice.build.json").is_file())
                self.accept(self.fetch(host, [release], [release]))
                self.assertIn(f"OLD=old/tree/tonic-{host}-{VERSION}/{exe}", self.output.read_text())
                self.reject(self.fetch(host, [practice], [release]), "has no artifact tonic-")

    def test_bad_baseline_does_not_select_practice(self):
        host = HOSTS[0]
        release = self.package(host, 1)
        self.reject(self.fetch(host, [release], [dict(release, digest=A), self.package(host, 2, practice=True)]), "recorded")

    def test_missing_old_compiler(self):
        host = HOSTS[0]
        self.reject(self.fetch(host, [self.package(host, 1)], [self.package(host, 2, practice=True, missing=True)]), "old/tree")


class Release(Fixture):
    def setUp(self):
        super().setUp()
        trained = self.sha
        self.write("pins", "llvm_commit=first\n")
        for target in TARGETS:
            self.write(f"profiles/{target}.txt", f"target {target}\nllvm first\nsource {trained}\n")
        self.write(TEST_HOST, (REPO / TEST_HOST).read_text())
        self.sha = self.commit()
        self.runs = {"9001": {"id": 9001, "path": STAGE2, "head_sha": self.sha, "status": "completed", "conclusion": "success",
                              "head_branch": "main", "run_attempt": 1},
                     "77": {"id": 77, "path": STAGE1, "head_sha": self.sha, "status": "completed", "conclusion": "success",
                            "head_branch": "main"},
                     "88": {"id": 88, "path": SPEED, "head_sha": self.sha, "status": "completed", "conclusion": "success"},
                     "66": {"id": 66, "path": CHECK, "head_sha": self.sha, "status": "completed", "conclusion": "success",
                            "head_branch": "main", "event": "push", "run_started_at": "2026-01-01T01:00:00Z"},
                     "99": {"id": 99, "path": MACS, "head_sha": self.sha, "status": "completed", "conclusion": "success",
                            "head_branch": "main", "event": "workflow_run", "display_title": "macs 66", "created_at": "2026-01-01T02:00:00Z"}}
        self.jobs = {"9001": {f"{host} / {job}": "success" for host in HOSTS for job in ("build", "package", "test", "features")},
                     "77": {f"build / machine / {host} / {part}": "success" for host in HOSTS
                            for part in ("test", "features", "pieces", *(("builds", "real") if host.endswith("-windows") else ()))},
                     "88": {f"speed ({host})": "success" for host in HOSTS}}
        self.jobs["9001"]["compare"] = self.jobs["77"]["build / compare / compare"] = "success"
        self.jobs["77"]["build / machine / windows-pieces"] = "skipped"
        self.jobs["77"]["build / x86_64-windows / native"] = "skipped"
        self.jobs["77"]["build / x86_64-windows / whole"] = "skipped"
        self.jobs["66"] = dict(self.jobs["77"], **{"pieces / compiler": "success"})
        self.jobs["99"] = {f"{host} / {part}": "success" for host in HOSTS if host.endswith("-macos") for part in ("test", "features", "pieces")}
        self.jobs["99"] |= {"tested": "success", "aarch64-macos / changed": "success", "compare / compare": "success"}
        self.long_runs = self.macs_runs = None
        self.answers = {f"repos-owner-tonic-compare-{self.sha}...main": {"status": "ahead"},
                        f"repos-owner-tonic-git-matching-refs-tags-v{VERSION}": [{"ref": f"refs/tags/v{VERSION}0"}],
                        "repos-owner-tonic-releases": [{"tag_name": f"v{VERSION}0"}]}
        self.manifests, self.speeds, self.archives = {}, {}, {}
        for host in HOSTS:
            builder = "aarch64-macos" if host == "x86_64-macos" else host
            self.manifests[host] = {
                "id": 9001, "path": STAGE2, "head_sha": self.sha, "attempt": 1, "builder": builder, "host": host,
                "compiler": "d" * 64, "seed": {"run_id": 77, "head_sha": self.sha, "inputs": "c" * 64,
                         "artifacts": {f"tonic-{builder}": A, BUILT_LLVM[builder]: B}}}
            self.archives[host] = f"tonic-{host}-{VERSION}{'.zip' if host.endswith('windows') else '.tar.xz'}"
            self.manifests[host]["archive"] = hashlib.sha256(host.encode()).hexdigest()
            self.speeds[host] = {
                "host": host, "new": {key: self.manifests[host][key] for key in ("id", "head_sha", "archive")},
                "old": {"id": 55, "head_sha": "d" * 40, "archive": "e" * 64},
                "times": {name: {"new": [1.0] * count, "old": [1.0] * count}
                          for name, count in (("startup", 1600), ("host", 1600), ("sqlite", 40), ("cxx", 20), ("real", 10))}}
        self.starts, self.tested, self.results, self.features = [{}], {}, {}, {}

    speed_run = "88"

    def release(self, version=VERSION):
        self.runs["9001"]["run_attempt"] = len(self.starts)
        for run, data in self.runs.items():
            (self.fake / run).write_text(json.dumps(data))
            jobs = [{"name": name, "conclusion": conclusion} for name, conclusion in self.jobs[run].items()]
            (self.fake / f"{run}-jobs").write_text("\n".join(json.dumps({"jobs": page}) for page in (jobs[:4], jobs[4:])))
        long_runs = [dict(self.runs["66"], path=CHECK)] if self.long_runs is None else self.long_runs
        (self.fake / "long-runs").write_text(json.dumps({"workflow_runs": long_runs}))
        macs_runs = [dict(self.runs["99"], path=MACS)] if self.macs_runs is None else self.macs_runs
        pages = [{"workflow_runs": macs_runs[:1]}, {"workflow_runs": macs_runs[1:]}]
        (self.fake / "macs-runs").write_text("\n".join(json.dumps(page) for page in pages))
        for name, answer in self.answers.items():
            (self.fake / name).write_text(json.dumps(answer))
        packages, speeds = self.work / "packages", self.work / "speeds"
        for folder in (packages, speeds):
            shutil.rmtree(folder, ignore_errors=True)
        for host, data in self.manifests.items():
            folder, archive = packages / f"tonic-{host}", self.archives[host]
            folder.mkdir(parents=True)
            (folder / f"tonic-{host}.build.json").write_text(json.dumps(data))
            if archive:
                (folder / archive).write_text(host)
                (folder / f"{archive}.sha256").write_text(f"{hashlib.sha256(host.encode()).hexdigest()}  {archive}\n")
        for host, data in self.speeds.items():
            (speeds / f"speed-{host}").mkdir(parents=True)
            (speeds / f"speed-{host}" / f"speed-{host}.json").write_text(json.dumps(data))
        started = {}
        for attempt, changes in enumerate(self.starts, 1):
            started = {name: changes.get(name, started.get(name, ("1", "success"))) for name in self.jobs["9001"]}
            jobs = [{"name": name, "started_at": start, "conclusion": conclusion} for name, (start, conclusion) in started.items()]
            (self.fake / f"9001-attempts-{attempt}-jobs").write_text(
                "\n".join(json.dumps({"jobs": page}) for page in (jobs[:4], jobs[4:])))
        results = self.work / "results"
        shutil.rmtree(results, ignore_errors=True)
        for host, data in self.manifests.items():
            path = results / f"results-{host}"
            path.mkdir(parents=True)
            (path / "build.json").write_text(json.dumps(self.results.get(host, data)))
            (path / "update.json").write_text(json.dumps({"attempt": self.tested.get(host, "1")}))
            path = results / f"results-{host}-features"
            path.mkdir()
            (path / "features.json").write_text(json.dumps({"attempt": "1", "compiler": "d" * 64} | self.features.get(host, {})))
        return self.python("release.py", "plan", "9001", self.speed_run, version, packages, results, speeds, self.work / "plan.json", GREEN="1")

    def change(self, data, key, value, message):
        saved = dict(data)
        if value is None:
            del data[key]
        else:
            data[key] = value
        with self.subTest(message):
            self.reject(self.release(), message)
        data.clear()
        data.update(saved)

    def test_accepts_a_run_and_a_seed_where_every_job_passed(self):
        self.accept(self.release())

    def test_refuses_a_commit_without_a_green_long_run_on_main(self):
        long, message = self.runs["66"], f"main's long run never tested {self.sha}"
        landing = dict(long, path=".github/workflows/landing.yml", event="workflow_dispatch")
        for runs in ([], [landing], [dict(long, head_sha="e" * 40)], [dict(long, event="workflow_dispatch")]):
            self.long_runs = runs
            self.reject(self.release(), message)
        self.long_runs = [dict(landing, id=67), long, dict(long, id=65)]
        self.accept(self.release())
        self.long_runs = None
        self.change(long, "conclusion", "failure", "run 66 is 'failure', not successful")
        self.change(long, "status", "in_progress", "run 66 is 'in_progress', not completed")
        self.change(long, "head_branch", "other", "run 66 is of 'other', not of main")
        long["run_attempt"] = 2
        for attempt, conclusion in ((1, "failure"), (2, "success")):
            job = {"name": "x86_64-linux / test", "started_at": str(attempt), "conclusion": conclusion}
            (self.fake / f"66-attempts-{attempt}-jobs").write_text(json.dumps({"jobs": [job]}))
        proc = self.release()
        self.accept(proc)
        self.assertIn("A job of main's long run ran more than once", proc.stdout)
        self.assertIn("x86_64-linux / test: failure in attempt 1, success in attempt 2", proc.stdout)
        del long["run_attempt"]
        self.change(self.jobs["66"], "build / x86_64-linux / short", "skipped", "short of run 66 is 'skipped'")
        self.change(self.jobs["66"], "build / x86_64-linux / short", "failure", "short of run 66 is 'failure'")
        self.change(self.jobs["66"], "build / aarch64-macos / native", "skipped", "native of run 66 is 'skipped'")
        self.change(self.jobs["66"], "build / aarch64-macos / whole", "skipped", "whole of run 66 is 'skipped'")
        self.change(self.jobs["66"], "build / machine / x86_64-macos / features", "skipped", "features of run 66 is 'skipped'")
        for name in ("build / machine / x86_64-macos / features", "build / compare / compare", "pieces / compiler"):
            self.change(self.jobs["66"], name, "failure", f"{name} of run 66 is 'failure'")
            self.change(self.jobs["66"], name, None, "run 66 has 0 jobs named")

    def test_refuses_a_commit_whose_macs_did_not_pass_every_test(self):
        macs, message = self.runs["99"], "the Macs never ran all their tests on the compilers of run 66"
        for runs in ([], [dict(macs, display_title="macs 65")], [dict(macs, display_title="macs 660")],
                     [dict(macs, path=CHECK)], [dict(macs, event="pull_request")]):
            self.macs_runs = runs
            self.reject(self.release(), message)
        self.macs_runs = [dict(macs, id=98), dict(macs, event="workflow_dispatch")]
        self.accept(self.release())
        self.macs_runs = [macs, dict(macs, id=100, conclusion="failure")]
        self.runs["100"], self.jobs["100"] = self.macs_runs[1], self.jobs["99"]
        self.reject(self.release(), "run 100 is 'failure', not successful")
        del self.runs["100"], self.jobs["100"]
        self.macs_runs = None
        self.change(macs, "created_at", "2026-01-01T00:59:59Z", "run 99 tested an earlier attempt of run 66")
        workflow = (self.repo / TEST_HOST).read_text()
        self.write(TEST_HOST, workflow.replace("""|| '["test", "features", "pieces"]'""", """|| '["test", "features"]'"""))
        head = self.commit()
        self.answers[f"repos-owner-tonic-compare-{head}...main"] = {"status": "identical"}
        for name in ("aarch64-macos / pieces", "x86_64-macos / pieces"):
            del self.jobs["99"][name]
        self.change(macs, "head_sha", head, "run 99 has 0 jobs named aarch64-macos / pieces")
        for name in ("aarch64-macos / pieces", "x86_64-macos / pieces"):
            self.jobs["99"][name] = "success"
        self.accept(self.release())
        self.change(macs, "conclusion", "failure", "run 99 is 'failure', not successful")
        self.change(macs, "conclusion", "skipped", "run 99 is 'skipped', not successful")
        self.change(macs, "status", "in_progress", "run 99 is 'in_progress', not completed")
        self.change(macs, "head_branch", "other", "run 99 is of 'other', not of main")
        macs["run_attempt"] = 2
        for attempt, conclusion in ((1, "failure"), (2, "success")):
            job = {"name": "x86_64-macos / test", "started_at": str(attempt), "conclusion": conclusion}
            (self.fake / f"99-attempts-{attempt}-jobs").write_text(json.dumps({"jobs": [job]}))
        self.assertIn("A job of the Macs' run ran more than once", self.release().stdout)
        del macs["run_attempt"]
        for name in self.jobs["99"]:
            self.change(self.jobs["99"], name, "failure", f"{name} of run 99 is 'failure'")
            self.change(self.jobs["99"], name, "skipped", f"{name} of run 99 is 'skipped'")
            self.change(self.jobs["99"], name, None, "run 99 has 0 jobs named")

    def test_the_macs_take_the_compilers_of_a_green_long_run_alone(self):
        self.accept(self.release())
        proc = self.python("provenance.py", "long-run", "66", GREEN="1")
        self.accept(proc)
        self.assertEqual(proc.stdout.strip(), self.sha)
        self.reject(self.python("provenance.py", "long-run", "77", GREEN="1"), "run 77 is '.github/workflows/stage1.yml'")
        for key, value, message in (("conclusion", "failure", "not successful"), ("event", "workflow_dispatch", "is not main's long run"),
                                    ("head_branch", "other", "not of main")):
            (self.fake / "66").write_text(json.dumps(dict(self.runs["66"], **{key: value})))
            self.reject(self.python("provenance.py", "long-run", "66", GREEN="1"), message)

    def test_reports_a_profile_older_than_what_ships(self):
        self.assertNotIn("::warning", self.release().stdout)
        self.write("src/main.cpp", "changed")
        self.write("pins", "llvm_commit=second\n")
        head = self.commit()
        self.runs["9001"]["head_sha"] = self.runs["66"]["head_sha"] = self.runs["99"]["head_sha"] = head
        for data in (*self.manifests.values(), *(speed["new"] for speed in self.speeds.values())):
            data["head_sha"] = head
        self.answers[f"repos-owner-tonic-compare-{head}...main"] = {"status": "identical"}
        proc = self.release()
        self.accept(proc)
        for target in TARGETS:
            self.assertIn(f"1 files of src changed after {target} was trained", proc.stdout)
            self.assertIn(f"{target} was trained on first, and pins names second", proc.stdout)

    def test_refuses_any_job_that_did_not_pass(self):
        for run, jobs in self.jobs.items():
            for name in jobs:
                self.change(jobs, name, "failure", f"{name} of run {run} is 'failure'")
            for conclusion in ("cancelled", "timed_out", "skipped"):
                self.change(jobs, next(iter(jobs)), conclusion, f"of run {run} is '{conclusion}'")

    def test_refuses_a_run_that_lost_a_test_or_the_comparison(self):
        for run, jobs in self.jobs.items():
            for name in [name for name in jobs if re.search(r"( / (test|features|pieces)|compare|speed \(.*\))$", name)]:
                self.change(jobs, name, None, f"run {run} has 0 jobs named")

    def test_refuses_an_unfinished_or_red_run(self):
        for run, data in self.runs.items():
            self.change(data, "status", "in_progress", f"run {run} is 'in_progress'")
            self.change(data, "conclusion", "failure", f"run {run} is 'failure'")
            self.change(data, "path", ".github/workflows/test.yml", f"run {run} is '.github/workflows/test.yml'")

    def test_refuses_packages_of_another_run(self):
        data = self.manifests["x86_64-linux"]
        self.change(data, "id", 9002, "id is 9002")
        self.change(data, "practice", True, "practice build")
        self.change(data, "head_sha", "f" * 40, "head_sha is")
        self.change(data, "seed", dict(data["seed"], run_id=78), "different seeds: [77, 78]")
        self.change(self.manifests, "x86_64-linux", None, "x86_64-linux.build.json")

    def test_accepts_jobs_that_ran_again_and_names_them(self):
        self.starts = [{"x86_64-linux / test": ("1", "failure")}, {"x86_64-linux / test": ("2", "success")}]
        self.tested["x86_64-linux"] = "2"
        proc = self.release()
        self.accept(proc)
        self.assertIn("x86_64-linux / test: failure in attempt 1, success in attempt 2", proc.stdout)
        self.starts = [{}, {f"x86_64-linux / {step}": ("2", "success") for step in ("build", "package", "test", "features")}]
        self.manifests["x86_64-linux"]["attempt"] = 2
        self.features["x86_64-linux"] = {"attempt": "2"}
        self.accept(self.release())

    def test_refuses_a_package_or_tests_that_are_not_the_newest(self):
        host = "x86_64-linux"
        rebuilt = {f"{host} / {step}": ("2", "success") for step in ("build", "package", "test")}
        for changes, attempt, tested, message in (
                (rebuilt, 1, "2", "the package is of attempt 1, and the newest is of attempt 2"),
                (rebuilt, 2, "1", "the results are of attempt 1, and the newest tests are of attempt 2"),
                ({f"{host} / build": ("2", "success")}, 1, "1", "the package of attempt 1 is older than the build of attempt 2"),
                ({f"{host} / package": ("2", "success")}, 2, "1", "the tests of attempt 1 are older than the package of attempt 2"),
                ({f"{host} / test": ("2", "failure")}, 1, "2", "the newest test job, of attempt 2, is 'failure'")):
            self.starts, self.manifests[host]["attempt"], self.tested[host] = [{}, changes], attempt, tested
            with self.subTest(message):
                self.reject(self.release(), f"{host}: {message}")

    def test_refuses_tests_of_another_package(self):
        self.results["x86_64-linux"] = dict(self.manifests["x86_64-linux"], archive="0" * 64)
        self.reject(self.release(), "the tests of x86_64-linux ran on another package")

    def test_refuses_an_archive_that_its_manifest_does_not_name(self):
        for host in HOSTS:
            archive, ending = self.archives[host], ".zip" if host.endswith("windows") else ".tar.xz"
            self.change(self.manifests[host], "archive", "1" * 64, f"{archive} is not the archive that its manifest names")
            self.change(self.archives, host, "", f"not one package of {host}")
            self.change(self.archives, host, f"tonic-other-{VERSION}{ending}", f"not one package of {host}")
            self.change(self.archives, host, f"tonic-{host}-{VERSION}-other{ending}", f"different versions: ['{VERSION}', '{VERSION}-other']")
            for version in (f"{VERSION}-practice", "0.0.1-practice", "0.1", "0.0.1-", "0.0.1-alpha.01", "0.0.1-alpha..1", "0.0.1+1", "00.0.1"):
                self.change(self.archives, host, f"tonic-{host}-{version}{ending}", f"not one package of {host}")

    def test_refuses_a_run_or_a_seed_outside_main(self):
        for run in ("9001", "77"):
            self.change(self.runs[run], "head_branch", "next", f"run {run} is of 'next', not of main")

    def test_lists_every_file_with_its_checksum(self):
        proc = self.release()
        self.accept(proc)
        plan = json.loads((self.work / "plan.json").read_text())
        self.assertEqual((plan["tag"], plan["commit"], plan["run"], len(plan["files"])), (f"v{VERSION}", self.sha, 9001, 18))
        for path in (self.work / "packages").rglob("*.*"):
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            self.assertEqual(plan["files"][path.name], {"sha256": digest, "size": path.stat().st_size})
            self.assertIn(f"| {path.name} | {path.stat().st_size} | {digest} |", proc.stdout)

    def test_refuses_a_run_without_its_speed_comparison(self):
        self.speed_run = ""
        self.reject(self.release(), "has no speed comparison")
        self.speed_run = "77"
        self.reject(self.release(), f"run 77 is {STAGE1!r}, not {SPEED!r}")
        self.speed_run = "88"
        data = self.speeds["x86_64-linux"]
        self.change(self.speeds, "x86_64-linux", None, "speed-x86_64-linux.json")
        self.change(data, "host", "aarch64-linux", "is of 'aarch64-linux'")
        self.change(data, "new", dict(data["new"], id=9002), "measured another package: id is 9002")
        self.change(data, "new", dict(data["new"], archive="0" * 64), "measured another package: archive")
        self.change(data, "old", dict(data["old"], id=56), "compared with different runs")
        for name in ("startup", "host", "sqlite", "cxx", "real"):
            count = len(data["times"][name]["new"])
            slower = {"new": [1.04] * count, "old": [1.0] * count}
            self.change(data["times"], name, slower, f"x86_64-linux: {name} is slower: +4.0%")
            self.change(data["times"], name, {"new": [1.0], "old": [1.0]}, f"{name} was not measured {count} times")
            self.change(data["times"], name, None, f"{name} was not measured {count} times")
        for entry in self.speeds.values():
            entry["old"]["id"] = 9001
        self.reject(self.release(), "compared with itself")

    def test_reports_every_passing_host(self):
        proc = self.release()
        self.accept(proc)
        for host in HOSTS:
            table = proc.stdout.split(f"| {host} | old | new | change |", 1)[1].split("\n\n", 1)[0]
            for workload in ("startup", "host", "sqlite", "cxx", "real"):
                self.assertRegex(table, rf"\| {workload} .* \+0\.0% \|")

    def test_reports_a_small_slowdown(self):
        self.speeds["x86_64-linux"]["times"]["cxx"]["new"] = [1.009] * 20
        self.speeds["x86_64-linux"]["times"]["sqlite"]["new"] = [1.02] * 40
        proc = self.release()
        self.accept(proc)
        self.assertIn("title=x86_64-linux is slower::sqlite +2.0%", proc.stdout)
        self.assertNotIn("title=x86_64-linux is slower::cxx", proc.stdout)
        self.assertIn("| cxx | 1.00 s | 1.01 s | +0.9% |", proc.stdout)

    def test_ignores_which_build_ran_first(self):
        self.speeds["x86_64-linux"]["times"]["startup"] = {"new": [1.0, 1.1] * 800, "old": [1.1, 1.0] * 800}
        proc = self.release()
        self.accept(proc)
        self.assertNotIn("title=x86_64-linux is slower", proc.stdout)

    def test_refuses_packages_from_another_version(self):
        for host, archive in self.archives.items():
            self.archives[host] = archive.replace(VERSION, VERSION + "-other")
        self.reject(self.release(), f"tonic-aarch64-linux-{VERSION}.tar.xz")

    def test_refuses_another_version(self):
        self.reject(self.release(VERSION + "-other"), f"tonic-aarch64-linux-{VERSION}-other.tar.xz")

    def test_refuses_a_used_version_or_a_commit_outside_main(self):
        self.change(self.answers, f"repos-owner-tonic-compare-{self.sha}...main", {"status": "diverged"}, "is not on main")
        self.change(self.answers, f"repos-owner-tonic-git-matching-refs-tags-v{VERSION}", [{"ref": f"refs/tags/v{VERSION}"}], f"the tag v{VERSION} exists")
        self.change(self.answers, "repos-owner-tonic-releases", [{"tag_name": f"v{VERSION}"}], f"the release v{VERSION} exists")
        for version in ("latest", f"{VERSION}-practice", "0.0.1-practice", "0.0.1-alpha.01", "0.0.1+1", f"{VERSION}\n"):
            with self.subTest(version):
                self.reject(self.release(version), "is not a version")

    def test_publishes_a_pre_release_as_one_and_never_as_the_latest(self):
        workflow = (REPO / ".github/workflows/release.yml").read_text()
        self.assertNotIn("inputs.version", workflow)
        self.assertNotRegex(workflow, r"(?m)^ +version:")
        self.assertIn('VERSION=$(python3 -B .github/scripts/provenance.py version)\n', workflow)
        self.assertIn('release.py plan "$RUN_ID" "$SPEED_RUN_ID" "$VERSION"', workflow)
        self.assertIn('echo "TAG=$(jq -r .tag plan.json)" >> "$GITHUB_ENV"', workflow)
        steps = re.findall("run: (gh release (?:create|edit) .*)", workflow)
        self.assertEqual(len(steps), 2)
        for version, kind, wanted, latest in (("1.2.3-beta.1", "a pre-release", "--prerelease=true", "--latest=false"),
                                              ("0.0.1", "a full release", "--prerelease=false", "--latest=true")):
            with self.subTest(version):
                for host, archive in self.archives.items():
                    self.archives[host] = f"tonic-{host}-{version}{'.zip' if host.endswith('windows') else '.tar.xz'}"
                self.answers[f"repos-owner-tonic-git-matching-refs-tags-v{version}"] = []
                proc = self.release(version)
                self.accept(proc)
                self.assertIn(f"Would publish v{version} as {kind} at", proc.stdout)
                shutil.copy2(self.work / "plan.json", self.repo / "plan.json")
                shutil.copytree(self.work / "packages", self.repo / "packages", dirs_exist_ok=True)
                create, publish = [self.run_script("bash", "-e", "-c", f"gh() {{ printf '%s\\n' \"$@\"; }}\n{step}", TAG=f"v{version}")
                                   for step in steps]
                for proc in (create, publish):
                    self.accept(proc)
                    self.assertIn(wanted, proc.stdout.splitlines())
                self.assertIn("--draft", create.stdout.splitlines())
                self.assertEqual(publish.stdout.splitlines(), ["release", "edit", f"v{version}", "--draft=false", wanted, latest])

    def test_nothing_is_uploaded_before_the_owner_approves(self):
        def approved(*reviews):
            (self.fake / "9001-approvals").write_text(json.dumps(reviews))
            return self.python("release.py", "approved", GREEN="1", GITHUB_REPOSITORY_OWNER="owner")
        review = {"state": "approved", "environments": [{"name": "release"}], "user": {"login": "owner"}}
        self.accept(approved(dict(review, state="rejected"), review))
        for reviews in ((), (dict(review, state="rejected"),), (dict(review, user={"login": "other"}),),
                        (dict(review, environments=[{"name": "other"}]),)):
            self.reject(approved(*reviews), "owner has not approved run 9001, so nothing is uploaded")

    def test_only_the_checked_files_are_published(self):
        self.accept(self.release())
        check = ("release.py", "check-files", self.work / "plan.json", self.work / "packages")
        self.accept(self.python(*check))
        archive = self.work / f"packages/tonic-x86_64-linux/tonic-x86_64-linux-{VERSION}.tar.xz"
        archive.write_text("other")
        self.reject(self.python(*check), "is not the file that was checked")
        archive.unlink()
        self.reject(self.python(*check), "expected")

    def test_asks_a_seed_for_the_parts_that_its_commit_defines(self):
        def seed_at(workflow):
            self.write(TEST_HOST, workflow)
            head = self.runs["77"]["head_sha"] = self.commit()
            self.answers[f"repos-owner-tonic-compare-{head}...main"] = {"status": "ahead"}

        jobs = self.jobs["77"]
        for name in [name for name in jobs if name.endswith(" / features")]:
            del jobs[name]
        self.reject(self.release(), "run 77 has 0 jobs named aarch64-linux / features")
        for name in [name for name in jobs if name.endswith((" / pieces", " / builds", " / real"))]:
            del jobs[name]
        seed_at("jobs:\n  test:\n    runs-on: x\n")
        self.accept(self.release())
        self.change(jobs, "build / machine / x86_64-linux / test", None, "run 77 has 0 jobs named x86_64-linux / test")
        self.change(self.jobs["9001"], "x86_64-linux / features", None, "run 9001 has 0 jobs named x86_64-linux / features")
        rows = "matrix.part\n          - { part: test, x }\n          - { part: features, x }\n"
        seed_at(rows)
        self.reject(self.release(), "run 77 has 0 jobs named aarch64-linux / features")
        now = (REPO / TEST_HOST).read_text()
        for workflow in (rows.replace("{ part: test,", "{ x"), rows.replace("{ part: features,", "{ results: x, part: features,"),
                         rows.replace("{ part: features,", "{ part: test,"), now.replace('["test", ', "["),
                         now.replace('"features"', '"test"'), now + "\n          - { part: more, x }\n", now.replace("fromJSON(", "fromJSON( ")):
            seed_at(workflow)
            self.reject(self.release(), "the workflow has test parts [")

    def test_a_windows_host_has_more_parts(self):
        self.change(self.jobs["66"], "build / machine / x86_64-windows / builds", None, "run 66 has 0 jobs named x86_64-windows / builds")
        self.change(self.jobs["77"], "build / machine / aarch64-windows / real", None, "run 77 has 0 jobs named aarch64-windows / real")

    def test_refuses_features_that_are_not_of_the_newest_package(self):
        host = "x86_64-linux"
        self.features[host] = {"compiler": "e" * 64}
        self.reject(self.release(), f"the features of {host} ran on another package")
        for attempt in ("2", None):
            self.features[host] = {"attempt": attempt}
            self.reject(self.release(), f"{host}: the results are of attempt")
        self.features.clear()
        self.starts = [{}, {f"{host} / {step}": ("2", "success") for step in ("build", "package", "test")}]
        self.manifests[host]["attempt"], self.tested[host] = 2, "2"
        self.reject(self.release(), f"{host}: the features of attempt 1 are older than the package of attempt 2")


class Inputs(Fixture):
    def test_isolate_leaves_only_the_inputs(self):
        self.reject(self.python("stage1_inputs.py", "isolate"), "only in CI")
        self.write("lib/data", "changed")
        self.reject(self.python("stage1_inputs.py", "isolate", GITHUB_ACTIONS="true"), "has changes")
        self.write("lib/data", "data")
        self.accept(self.python("stage1_inputs.py", "isolate", GITHUB_ACTIONS="true"))
        left = {path.relative_to(self.repo).as_posix() for path in self.repo.rglob("*")
                if path.is_file() and ".git" not in path.relative_to(self.repo).parts}
        self.assertEqual(left, {"src/main.cpp", "lib/data", "tests/cache.cpp", STAGE1, "LICENSE", "NOTICES", "README.md"})


class Package(Fixture):
    def setUp(self):
        super().setUp()
        (self.repo / "tools").mkdir()
        shutil.copy2(REPO / "tools/licence_files.sh", self.repo / "tools")
        shutil.copy2(REPO / "cmake/linker-names.txt", self.repo / "cmake")
        names = subprocess.run(["sh", "tools/licence_files.sh"], cwd=self.repo, check=True, stdout=subprocess.PIPE,
                               text=True).stdout.split()
        self.licences = {name: b"staged" if name.startswith("lib/llvm/") else (REPO / name).read_bytes()
                         for name in names if name != "LICENSE"}
        for name, text in self.licences.items():
            if not name.startswith("lib/llvm/"):
                (self.repo / name).parent.mkdir(parents=True, exist_ok=True)
                (self.repo / name).write_bytes(text)

    def package(self, host, builder, target, executable, practice=(), inputs="c" * 64):
        seed = {"run_id": 77, "path": STAGE1, "head_sha": self.sha, "inputs": inputs,
                "artifacts": {f"tonic-{builder}": A, BUILT_LLVM[builder]: B}}
        if practice:
            seed["practice"] = True
            del seed["artifacts"][BUILT_LLVM[builder]]
        (self.work / "seed.json").write_text(json.dumps(seed))
        self.accept(self.python("provenance.py", *practice, "write-raw", host, self.work / "seed.json", "raw.json"))
        self.assertEqual(json.loads((self.repo / "raw.json").read_text())["target"], target)
        tree = self.work / "tree"
        (tree / "lib").mkdir(parents=True)
        (tree / executable).write_bytes(b"compiler")
        (tree / "lib" / "marker").write_text("lib")
        self.tools = (REPO / "cmake/linker-names.txt").read_text().split() + ["clang-scan-deps", "clang-scan-deps-1.2"]
        self.tools = [name + Path(executable).suffix for name in self.tools]
        for name in self.tools:
            (tree / name).write_bytes(b"tool")
        for name, text in self.licences.items():
            (tree / name).parent.mkdir(parents=True, exist_ok=True)
            (tree / name).write_bytes(text)
        subprocess.run(["tar", "-cf", self.repo / "raw.tar", "-C", tree, "."], check=True)
        return self.run_script("bash", ".github/scripts/package.sh", *practice, host, "raw.tar", "raw.json")

    def check_version(self, ending):
        self.write("version", "1.2.3-beta.4" + ending)
        self.accept(self.package("aarch64-linux", "aarch64-linux", "aarch64-linux-musl", "tonic"))
        self.assertTrue((self.repo / "build/package/tonic-aarch64-linux-1.2.3-beta.4.tar.xz").is_file())

    def test_version_from_file(self):
        self.check_version("\n")

    def test_version_from_windows_checkout(self):
        self.check_version("\r\n")

    def test_refuses_invalid_version_before_packaging(self):
        for text in ("", "1.2.3\n2.3.4\n", "1.2.3\n\n", "latest\n", "1.2.3-practice\n"):
            with self.subTest(text):
                self.write("version", text)
                self.reject(self.run_script("bash", ".github/scripts/package.sh", "aarch64-linux", "raw.tar", "raw.json"),
                            "is not a version")
                self.assertFalse((self.repo / "dist").exists())

    def check_practice(self, host, builder, target, executable, extension):
        self.accept(self.package(host, builder, target, executable, PRACTICE))
        self.reject(self.run_script("bash", ".github/scripts/package.sh", host, "raw.tar", "raw.json"), "practice build")
        shutil.copytree(self.repo / "build/package", self.repo / "dist", dirs_exist_ok=True)
        dist = self.repo / "dist"
        name = f"tonic-{host}-{VERSION}-practice{extension}"
        self.assertEqual(sorted(path.name for path in dist.iterdir() if path.is_file()),
                         sorted([name, name + ".sha256", f"tonic-{host}-practice.build.json"]))
        manifest = dist / f"tonic-{host}-practice.build.json"
        self.assertIs(json.loads(manifest.read_text())["practice"], True)
        self.assertEqual(json.loads(manifest.read_text())["seed"]["artifacts"], {f"tonic-{builder}": A})
        verify = ("bash", ".github/scripts/verify-release.sh")
        self.accept(self.run_script(*verify, *PRACTICE, host))
        self.reject(self.run_script(*verify, host), "is a practice build, not a release")
        release = dist / name.replace("-practice", "")
        (dist / name).rename(release)
        (dist / f"{name}.sha256").unlink()
        digest = hashlib.sha256(release.read_bytes()).hexdigest()
        (dist / f"{release.name}.sha256").write_text(f"{digest}  {release.name}\n")
        manifest = manifest.rename(dist / f"tonic-{host}.build.json")
        self.reject(self.run_script(*verify, host), "practice build")
        data = json.loads(manifest.read_text())
        del data["practice"]
        manifest.write_text(json.dumps(data))
        self.reject(self.run_script(*verify, host), f"contains {name.removesuffix(extension)}")

    def test_practice(self):
        self.check_practice("aarch64-linux", "aarch64-linux", "aarch64-linux-musl", "tonic", ".tar.xz")

    def test_practice_tests_name_the_commit_of_lib(self):
        verify = ("bash", ".github/scripts/verify-release.sh", *PRACTICE, "aarch64-linux")
        inputs = self.python("stage1_inputs.py", "digest", self.sha).stdout.strip()
        self.write("lib/data", "changed")
        head = self.commit()
        for sha in (self.sha, head):
            with self.subTest(sha):
                self.env["GITHUB_SHA"] = sha
                shutil.rmtree(self.work / "tree", ignore_errors=True)
                self.accept(self.package("aarch64-linux", "aarch64-linux", "aarch64-linux-musl", "tonic", PRACTICE, inputs))
                shutil.rmtree(self.repo / "dist")
                shutil.copytree(self.repo / "build/package", self.repo / "dist")
                proc = self.run_script(*verify)
                self.accept(proc)
                if sha == head:
                    self.warned(proc, head)
                else:
                    self.assertNotIn("::warning", proc.stdout)
                    self.assertFalse((self.work / "summary").exists())

    def test_practice_windows(self):
        self.check_practice("x86_64-windows", "x86_64-windows", "x86_64-windows-gnu", "tonic.exe", ".zip")

    def test_practice_refuses_a_release(self):
        self.accept(self.package("aarch64-linux", "aarch64-linux", "aarch64-linux-musl", "tonic"))
        self.reject(self.run_script("bash", ".github/scripts/package.sh", *PRACTICE, "aarch64-linux", "raw.tar", "raw.json"),
                    "not a practice build")
        shutil.copytree(self.repo / "build/package", self.repo / "dist", dirs_exist_ok=True)
        self.reject(self.run_script("bash", ".github/scripts/verify-release.sh", *PRACTICE, "aarch64-linux"),
                    "provenance:")

    def check_licence(self, name, text, message):
        if text is None:
            del self.licences[name]
        else:
            self.licences[name] = text
        self.accept(self.package("aarch64-linux", "aarch64-linux", "aarch64-linux-musl", "tonic"))
        shutil.copytree(self.repo / "build/package", self.repo / "dist", dirs_exist_ok=True)
        self.reject(self.run_script("bash", ".github/scripts/verify-release.sh", "aarch64-linux"), message)

    def test_licence_missing(self):
        name = "lib/libc/include/any-linux-any/LICENSES/preferred/GPL-2.0"
        self.check_licence(name, None, f"has no {name}")

    def test_licence_missing_from_llvm(self):
        name = "lib/llvm/libunwind/LICENSE.TXT"
        self.check_licence(name, None, f"has no {name}")

    def test_licence_changed(self):
        name = "lib/libc/glibc/COPYING.LIB"
        self.check_licence(name, self.licences[name][:-9], f"verify: {name} in ")

    def corrupted(self, path, host, command, message, changes):
        saved = path.read_text()
        path.write_text(json.dumps(dict(json.loads(saved), **changes)))
        self.reject(self.run_script(*command, host), message)
        path.write_text(saved)

    def check_host(self, host, builder, target, executable):
        self.accept(self.package(host, builder, target, executable))
        shutil.copytree(self.repo / "build/package", self.repo / "dist", dirs_exist_ok=True)
        verify = ("bash", ".github/scripts/verify-release.sh")
        self.accept(self.run_script(*verify, host))
        self.assertIn(f"/{executable}\n", self.output.read_text())
        unpacked = next((self.repo / "dist/tree").iterdir())
        self.assertEqual([name for name in self.tools if not (unpacked / name).exists()], [])
        manifest = self.repo / "dist" / f"tonic-{host}.build.json"
        llvm = BUILT_LLVM[builder]
        seed = {"run_id": 77, "head_sha": self.sha, "inputs": "c" * 64, "artifacts": {f"tonic-{builder}": A, llvm: B}}
        self.assertEqual(json.loads(manifest.read_text()).get("seed"), seed)
        for changes, message in ((dict(run_id=0), "seed run id"), (dict(head_sha="main"), "seed head_sha"),
                                 (dict(inputs="bad"), "seed inputs"), (dict(extra=1), "seed fields"),
                                 (dict(artifacts={f"tonic-{builder}": A}), "seed artifacts are not"),
                                 (dict(artifacts={f"tonic-{builder}": A, llvm: "bad"}), f"seed digest of {llvm}")):
            self.corrupted(manifest, host, verify, message, {"seed": dict(seed, **changes)})
        built = json.loads(manifest.read_text())
        manifest.write_text(json.dumps(dict(built, attempt=2)))
        self.accept(self.run_script(*verify, host))
        manifest.write_text(json.dumps(built))
        for key, value in (("head_sha", "f" * 40), ("attempt", 4), ("attempt", 0), ("attempt", True), ("id", 9002), ("builder", "other"),
                           ("compiler", "0" * 64), ("archive", "1" * 64), ("path", STAGE1)):
            self.corrupted(manifest, host, verify, f"manifest {key}", {key: value})
        self.corrupted(manifest, host, verify, "manifest fields", {"extra": 1})
        checksum = next((self.repo / "dist").glob("*.sha256"))
        saved = checksum.read_text()
        checksum.write_text("0" * 64 + saved[64:])
        self.reject(self.run_script(*verify, host), "checksum")
        checksum.write_text(saved)
        shutil.copy2(checksum.with_suffix(""), self.repo / "dist" / f"tonic-{host}-9.9.9.zip")
        self.reject(self.run_script(*verify, host), "2 release archives")
        raw = json.loads((self.repo / "raw.json").read_text())
        for changes, message in ((dict(head_sha="e" * 40), "manifest head_sha"), (dict(target="other"), "manifest target"),
                                 (dict(attempt=4), "manifest attempt"),
                                 (dict(seed=dict(raw["seed"], artifacts={"tonic-other": A, llvm: B})), "seed artifacts are not"),
                                 (dict(seed=dict(raw["seed"], inputs="bad")), "seed inputs")):
            (self.repo / "raw.json").write_text(json.dumps(dict(raw, **changes)))
            self.reject(self.run_script("bash", ".github/scripts/package.sh", host, "raw.tar", "raw.json"), message)

    def test_release_needs_the_llvm_artifact(self):
        seed = {"run_id": 77, "path": STAGE1, "head_sha": self.sha, "inputs": "c" * 64, "artifacts": {"tonic-aarch64-linux": A}}
        (self.work / "seed.json").write_text(json.dumps(seed))
        self.reject(self.python("provenance.py", "write-raw", "aarch64-linux", self.work / "seed.json", "raw.json"),
                    "the seed has no llvm-aarch64-linux")

    def test_macos(self):
        self.check_host("x86_64-macos", "aarch64-macos", "x86_64-macos", "tonic")

    def test_linux(self):
        self.check_host("aarch64-linux", "aarch64-linux", "aarch64-linux-musl", "tonic")

    def test_windows(self):
        self.check_host("x86_64-windows", "x86_64-windows", "x86_64-windows-gnu", "tonic.exe")


class Prebuilt(Fixture):
    def fetch(self, run=STAGE1, corrupt=False, branch="main", **changes):
        (self.work / "llvm").mkdir(exist_ok=True)
        (self.work / "llvm" / ".configuration").write_text("configuration")
        subprocess.run(["tar", "-cf", "llvm-host.tar", "-C", "llvm", "."], cwd=self.work, check=True)
        subprocess.run(["cmake", "-E", "tar", "cf", self.fake / "zip", "--format=zip", "llvm-host.tar"],
                       cwd=self.work, check=True)
        digest = "sha256:" + hashlib.sha256((self.fake / "zip").read_bytes()).hexdigest()
        artifact = dict({"id": 5, "created_at": "2026-01-02", "expired": False, "digest": B if corrupt else digest,
                         "workflow_run": {"id": 123, "head_branch": branch, "head_sha": self.sha, "repository_id": 1,
                                          "head_repository_id": changes.pop("fork", 1)}}, **changes)
        (self.fake / "found").write_text(json.dumps({"artifacts": [artifact]}))
        (self.fake / "run").write_text(json.dumps({"path": run}))
        return self.run_script("bash", ".github/scripts/prebuilt.sh", "llvm-host", "build/llvm")

    def test_unpacks_a_stage_1_build(self):
        self.accept(self.fetch(branch="next"))
        self.accept(self.fetch())
        self.assertEqual((self.repo / "build/llvm/.configuration").read_text(), "configuration")

    def test_rejects_anything_else(self):
        self.reject(self.fetch(corrupt=True), "recorded")
        for changes in (dict(expired=True), dict(fork=2), dict(branch="other"), dict(run=".github/workflows/check.yml")):
            self.reject(self.fetch(**changes), "dispatch stage1")


class Tools(Fixture):
    TOOLS = ("llvm-tblgen", "clang-tblgen", "llvm-ar", "llvm-ranlib", "llvm-rc")

    def take(self, builder="x86_64-linux", recorded=True, corrupt=False, held=True, expired=False, missing=None, mode=(), newest=None, **env):
        cross = builder.endswith("-windows") or builder == "x86_64-macos"
        name = f"llvm-{'cross-' if cross else ''}{builder}"
        suffix = ".exe" if builder.endswith("-windows") else ""
        tree = self.work / "install"
        shutil.rmtree(tree, ignore_errors=True)
        for tool in (*self.TOOLS, "llvm-libtool-darwin", "llvm-nm", "llvm-profdata", "clang"):
            if tool != missing:
                (tree / "bin").mkdir(parents=True, exist_ok=True)
                (tree / "bin" / (tool + suffix)).write_text(tool)
                (tree / "bin" / (tool + suffix)).chmod(0o755)
        subprocess.run(["tar", "-cf", f"{name}.tar", "-C", tree.name, "."], cwd=self.work, check=True)
        (self.fake / "zip").unlink(missing_ok=True)
        subprocess.run(["cmake", "-E", "tar", "cf", self.fake / "zip", "--format=zip", f"{name}.tar"], cwd=self.work, check=True)
        digest = "sha256:" + hashlib.sha256((self.fake / "zip").read_bytes()).hexdigest()
        if corrupt:
            (self.fake / "zip").write_bytes(b"other")
        entry = {"id": 5, "name": name, "expired": expired, "digest": digest if held else B}
        if newest:
            entry.update(created_at="2026-01-02", workflow_run={"id": 78, "head_branch": "main", "head_sha": self.sha,
                                                                "repository_id": 1, "head_repository_id": 1})
        (self.fake / "found").write_text(json.dumps({"artifacts": [entry] if recorded or newest else []}))
        (self.fake / "run").write_text(json.dumps({"path": STAGE1}))
        (self.fake / "contents").write_text(json.dumps({"content": base64.encodebytes((newest or "").encode()).decode()}))
        self.write("pins", "llvm_commit=first\n")
        (self.work / "seed.json").write_text(json.dumps(
            {"run_id": 77, "head_sha": self.sha, "artifacts": {name: digest} if recorded else {}}))
        (self.repo / "tools").mkdir(exist_ok=True)
        self.write("tests/native-tools.sh", "#!/bin/sh\necho built $*\n")
        (self.repo / "tests/native-tools.sh").chmod(0o755)
        shutil.copy2(REPO / "tools/llvm_tools.sh", self.repo / "tools")
        shutil.rmtree(self.repo / "build", ignore_errors=True)
        return self.run_script("bash", ".github/scripts/llvm-tools.sh", builder, self.work / "seed.json", *mode, **env)

    def taken(self):
        return {path.name for path in (self.repo / "build/stage1/llvm/bin").iterdir()}

    def test_release_takes_the_recorded_tools(self):
        proc = self.take()
        self.accept(proc)
        self.assertNotIn("built --tools", proc.stdout)
        tools = self.repo / "build/stage1/llvm/bin"
        self.assertEqual({path.name for path in tools.iterdir()}, set(self.TOOLS))
        self.assertTrue(all(os.access(path, os.X_OK) for path in tools.iterdir()))

    def test_macos_also_takes_its_own_tools(self):
        self.accept(self.take("aarch64-macos"))
        self.assertEqual(self.taken(), {*self.TOOLS, "llvm-libtool-darwin", "llvm-nm"})

    def test_a_cross_built_host_takes_the_tools_stored_with_its_llvm(self):
        self.accept(self.take("x86_64-macos"))
        self.assertEqual(self.taken(), {*self.TOOLS, "llvm-libtool-darwin", "llvm-nm"})
        self.accept(self.take("x86_64-windows"))
        self.assertEqual(self.taken(), {f"{tool}.exe" for tool in self.TOOLS})

    def test_training_also_takes_the_profile_tool(self):
        self.accept(self.take(mode=("--profile-tools",)))
        self.assertEqual(self.taken(), {*self.TOOLS, "llvm-profdata"})
        self.reject(self.take(mode=("--profile-tools",), missing="llvm-profdata"), "has no ./bin/llvm-profdata")
        self.assertIn("built --profile-tools", self.take(mode=("--profile-tools",), recorded=False, PRACTICE="--practice").stdout)

    def test_release_refuses_any_other_tools(self):
        for changes, message in ((dict(corrupt=True), "recorded"), (dict(held=False), "no longer holds"),
                                 (dict(expired=True), "no longer holds"), (dict(recorded=False), "the seed has no llvm-x86_64-linux"),
                                 (dict(missing="llvm-rc"), "llvm-rc")):
            with self.subTest(message):
                proc = self.take(**changes)
                self.reject(proc, message)
                self.assertNotIn("built --tools", proc.stdout)

    def test_practice_takes_the_tools_of_another_run_with_the_same_pins(self):
        proc = self.take(recorded=False, newest="llvm_commit=first\n", mode=("--profile-tools",), PRACTICE="--practice")
        self.accept(proc)
        self.assertNotIn("built", proc.stdout.replace("built here", ""))
        self.assertIn("from stage 1 run 78", proc.stdout)
        self.assertEqual(self.taken(), {*self.TOOLS, "llvm-profdata"})
        for changes in (dict(newest="llvm_commit=second\n"), dict(newest="llvm_commit=first\n", missing="llvm-rc"),
                        dict(newest="llvm_commit=first\n", corrupt=True)):
            proc = self.take(recorded=False, PRACTICE="--practice", **changes)
            self.accept(proc)
            self.assertIn("built --tools", proc.stdout)
        proc = self.take(recorded=False, newest="llvm_commit=first\n")
        self.reject(proc, "the seed has no llvm-x86_64-linux")

    def test_builds_the_tools_that_stage_1_does_not_have(self):
        for proc in (self.take("x86_64-windows", missing="llvm-rc", PRACTICE="--practice"),
                     self.take(recorded=False, PRACTICE="--practice")):
            self.accept(proc)
            self.assertIn("built --tools", proc.stdout)
        self.assertNotIn("built --tools", self.take(PRACTICE="--practice").stdout)
        self.reject(self.take(corrupt=True, PRACTICE="--practice"), "recorded")


class Compare(Fixture):
    def results(self):
        for host in HOSTS:
            for name in ("determinism", "programs", "ubsan", "asan", "tsan"):
                self.write(f"results/results-{host}/{name}.txt", "target test passed digest\n")

    def test_digests(self):
        script = ("bash", ".github/scripts/compare-digests.sh")
        self.reject(self.run_script(*script), "no host produced results")
        self.results()
        self.accept(self.run_script(*script))
        shutil.rmtree(self.repo / "results")
        self.results()
        self.write("results/results-x86_64-linux/programs.txt", "target test passed other\n")
        self.reject(self.run_script(*script), "programs: x86_64-linux differs")
        shutil.rmtree(self.repo / "results")
        self.results()
        (self.repo / "results/results-x86_64-windows/tsan.txt").unlink()
        self.reject(self.run_script(*script), "missing tsan results from x86_64-windows")
        shutil.rmtree(self.repo / "results")
        self.results()
        shutil.rmtree(self.repo / "results/results-x86_64-windows")
        self.reject(self.run_script(*script), "expected results from exactly")
        for only, accepted in (("", False), (HOSTS[0], True), (f"{HOSTS[0]} {HOSTS[1]}", False), (HOSTS[1], False)):
            shutil.rmtree(self.repo / "results")
            self.results()
            for host in HOSTS[1:]:
                shutil.rmtree(self.repo / f"results/results-{host}")
            proc = self.run_script(*script, ONLY_HOSTS=only)
            self.accept(proc) if accepted else self.reject(proc, "expected results from exactly")

    def test_a_mac_may_leave_out_the_other_targets_alone(self):
        script = ("bash", ".github/scripts/compare-digests.sh")
        macs = "aarch64-macos x86_64-macos"
        rows = {name: "".join(f"{target} c passed {target}-digest\n" for target in
                              ("aarch64-macos", "x86_64-macos", "x86_64-macos.11.0", "x86_64-linux-musl")) for name in ("ubsan", "asan", "tsan")}
        programs = ("aarch64-macos hello a", "x86_64-macos hello b", "x86_64-macos.11.0 hello c", "wasm32-freestanding wasm d")

        def results(mac):
            shutil.rmtree(self.repo / "results", ignore_errors=True)
            self.results()
            for host in HOSTS:
                self.write(f"results/results-{host}/programs.txt", "".join(f"{row}\n" for row in programs[host == "x86_64-macos":]))
                for name, text in rows.items():
                    if host.endswith("-macos"):
                        text = "".join(line for line in text.splitlines(True) if line.split()[0] in (host, f"{host}.11.0"))
                    self.write(f"results/results-{host}/{name}.txt", mac(text) if host == "x86_64-macos" else text)
        results(str)
        self.accept(self.run_script(*script, OWN_TARGETS=macs))
        self.reject(self.run_script(*script), "ubsan: ")
        self.reject(self.run_script(*script, OWN_TARGETS="aarch64-macos"), "ubsan: x86_64-macos differs")
        self.reject(self.run_script(*script, OWN_TARGETS=" ".join(HOSTS)), "nothing to compare")
        for name, change in (("a lost row", lambda text: text.replace("x86_64-macos.11.0 c passed x86_64-macos.11.0-digest\n", "")),
                             ("another digest", lambda text: text.replace("macos-digest", "other")),
                             ("a row of another target", lambda text: text + "x86_64-linux-musl c passed other\n")):
            with self.subTest(name):
                results(change)
                self.reject(self.run_script(*script, OWN_TARGETS=macs), "asan: x86_64-macos differs")
        results(str)
        for kept in (programs[1:3], programs[2:], programs):
            self.write("results/results-x86_64-macos/programs.txt", "".join(f"{row}\n" for row in kept))
            self.reject(self.run_script(*script, OWN_TARGETS=macs), "programs: x86_64-macos differs")
        results(str)
        self.write("results/results-aarch64-macos/programs.txt", f"{programs[0]}\n{programs[3]}\n")
        self.reject(self.run_script(*script, OWN_TARGETS=macs), "programs: aarch64-macos differs")

    def test_chains(self):
        script = ("bash", ".github/scripts/require-chains.sh")
        self.results()
        self.accept(self.run_script(*script, RESULT_MAC="success", RESULT_HOST="success"))
        for result in ("failure", "skipped", "cancelled", ""):
            self.reject(self.run_script(*script, RESULT_MAC=result, RESULT_HOST="success"), "did not succeed")
            self.reject(self.run_script(*script, RESULT_MAC="success", RESULT_HOST=result), "did not succeed")
        shutil.rmtree(self.repo / "results/results-x86_64-windows")
        self.reject(self.run_script(*script, RESULT_MAC="success", RESULT_HOST="success"), "missing results")


if __name__ == "__main__":
    unittest.main()
