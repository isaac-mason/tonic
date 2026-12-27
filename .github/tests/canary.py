#!/usr/bin/env python3
import hashlib
import json
import os
import shutil
import subprocess
import tarfile
import unittest
import zipfile

from provenance import CHECK, HOSTS, REPO, TEST_HOST, VERSION, Fixture

GH = r"""#!/usr/bin/env python3
import json, os, shutil, sys
from pathlib import Path
fake = Path(os.environ["FAKE"])
command, *args = sys.argv[1:]
if command == "api":
    path = args[-1].removeprefix("repos/owner/tonic/")
    if path.endswith("/zip"):
        sys.stdout.buffer.write((fake / path.split("/")[-2]).read_bytes())
    else:
        print(json.dumps(json.loads((fake / "answers").read_text())[path]))
elif command == "release":
    with (fake / "calls").open("a") as calls:
        print(json.dumps(args), file=calls)
    if args[0] == "upload":
        for name in args[2:]:
            shutil.copy(name, fake / "assets")
    if args[0] == "download":
        shutil.copytree(fake / "assets", args[-1])
        if os.environ.get("DAMAGE"):
            next(Path(args[-1]).iterdir()).write_bytes(b"wrong")
else:
    sys.exit(1)
"""


class Canary(Fixture):
    def setUp(self):
        super().setUp()
        (self.fake / "gh").write_text(GH)
        (self.fake / "assets").mkdir()
        self.write(TEST_HOST, "test")
        self.write("cmake/linker-names.txt", (REPO / "cmake/linker-names.txt").read_text())
        self.git("add", ".")
        subprocess.run(["git", "commit", "-qm", "tested"], cwd=self.repo, check=True,
                       env=dict(os.environ, GIT_COMMITTER_DATE="2026-12-27T01:00:00+10:00"))
        self.sha = self.git("rev-parse", "HEAD")
        self.tag = f"v0.0.0-canary-20261226-{self.sha[:8]}"
        self.run_data = dict(id=66, path=CHECK, head_sha=self.sha, status="completed", conclusion="success",
                             head_branch="main", event="push", head_repository={"full_name": "owner/tonic"})
        self.releases = [dict(tag_name=f"v{VERSION}", draft=False)]
        self.workflows = dict(name="workflows", sha=self.git("rev-parse", "HEAD:.github/workflows"))
        self.artifacts = []
        self.answers = {
            "actions/runs/66": self.run_data,
            "actions/runs/66/jobs?filter=latest&per_page=100": {
                "jobs": [dict(name=name, conclusion="success") for name in ["compare", "compiler", *(f"{h} / test" for h in HOSTS)]]},
            "actions/runs/66/artifacts?per_page=100": {"artifacts": self.artifacts},
            "releases?per_page=100": self.releases,
            "contents/.github?ref=main": [self.workflows],
            f"git/matching-refs/tags/{self.tag}": [],
        }

    def prepare(self, hosts=HOSTS):
        for index, host in enumerate(hosts):
            tree = self.work / host
            (tree / "lib").mkdir(parents=True)
            (tree / "lib/header").write_bytes(b"header")
            windows = host.endswith("-windows")
            (tree / ("tonic.exe" if windows else "tonic")).write_bytes(b"compiler")
            for tool in ["clang-scan-deps", "clang-scan-deps-22.1", *(self.repo / "cmake/linker-names.txt").read_text().split()]:
                if windows:
                    (tree / f"{tool}.exe").write_bytes(b"wrapper")
                else:
                    (tree / tool).symlink_to("tonic")
            name = f"tonic-{host}"
            with tarfile.open(self.work / "raw.tar", "w") as archive:
                archive.add(tree, ".")
            path = self.fake / str(index)
            with zipfile.ZipFile(path, "w") as packed:
                packed.write(self.work / "raw.tar", f"{name}.tar")
            self.artifacts.append(dict(id=index, name=name, digest="sha256:" + hashlib.sha256(path.read_bytes()).hexdigest()))

    def invoke(self, command="packages", **env):
        (self.fake / "answers").write_text(json.dumps(self.answers))
        return self.python("canary.py", command, "66", self.sha, **env)

    def calls(self):
        path = self.fake / "calls"
        return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []

    def test_skip(self):
        self.releases[0]["draft"] = True
        for reason in ("has no release yet", "exists already", "workflows differ"):
            result = self.invoke()
            self.accept(result)
            self.assertIn(reason, result.stdout)
            self.assertFalse(self.output.exists())
            self.releases[0]["draft"] = False
            if len(self.releases) == 1:
                self.releases.append(dict(tag_name=self.tag, draft=False))
            else:
                self.releases.pop()
                self.workflows["sha"] = "b" * 40
        self.assertEqual(self.calls(), [])

    def test_wrong_run(self):
        for key, value, reason in (("conclusion", "failure", "not successful"), ("event", "pull_request", "not a push"),
                                   ("head_repository", {"full_name": "fork/tonic"}, "not a push"), ("head_branch", "other", "not a push"),
                                   ("path", ".github/workflows/other.yml", "not '.github/workflows/check.yml'")):
            before = self.run_data[key]
            self.run_data[key] = value
            self.reject(self.invoke(), reason)
            self.run_data[key] = before
        self.assertEqual(self.calls(), [])

    def test_missing_host(self):
        self.prepare(HOSTS[1:])
        self.reject(self.invoke(), f"has no tonic-{HOSTS[0]}.tar")

    def test_changed_byte(self):
        self.prepare()
        script = self.repo / "package"
        script.write_text(script.read_text().replace('cp -R "$input/lib" "$stage/$name/lib"',
                          'cp -R "$input/lib" "$stage/$name/lib"\nprintf Header > "$stage/$name/lib/header"'))
        self.reject(self.invoke(), "differs from the tested files")

    def test_publish(self):
        self.prepare()
        self.accept(self.invoke())
        self.assertEqual(self.output.read_text(), "ready=true\n")
        self.assertEqual(self.calls(), [])
        self.accept(self.invoke("publish"))
        create, upload, download, edit = self.calls()
        flags = ["--prerelease", "--latest=false", "--target", self.sha]
        self.assertEqual(create[:-1], ["create", self.tag, "--draft", *flags, "--title", self.tag, "--notes"])
        for phrase in (self.sha, "actions/runs/66", "profile", "speed", "glibc 2.38", "libstdc++", "Ubuntu 24.04", "larger downloads"):
            self.assertIn(phrase, create[-1])
        names = [f"canary/packages/tonic-{host}-{self.tag[1:]}{'.zip' if host.endswith('windows') else '.tar.xz'}" for host in HOSTS]
        self.assertEqual(upload, ["upload", self.tag, *sorted(names + [name + ".sha256" for name in names])])
        self.assertEqual(download, ["download", self.tag, "--dir", "uploaded"])
        self.assertEqual(edit, ["edit", self.tag, "--draft=false", *flags])

    def test_resume_draft_and_check_upload(self):
        self.prepare()
        draft = dict(tag_name=self.tag, draft=True, target_commitish=self.sha, assets=[])
        self.releases.append(draft)
        self.accept(self.invoke())
        existing = next((self.repo / "canary/packages").iterdir())
        shutil.copy(existing, self.fake / "assets")
        draft["assets"].append(dict(name=existing.name))
        self.reject(self.invoke("publish", DAMAGE="yes"), "not the file that was checked")
        upload, download = self.calls()
        self.assertEqual(upload[:2], ["upload", self.tag])
        self.assertEqual(len(upload), 13)
        self.assertNotIn(f"canary/packages/{existing.name}", upload)
        self.assertEqual(download, ["download", self.tag, "--dir", "uploaded"])

    def test_no_release_tag(self):
        self.prepare()
        self.accept(self.invoke())
        plan = self.repo / "canary/plan.json"
        plan.write_text(json.dumps(dict(json.loads(plan.read_text()), tag="v1.0.0")))
        self.accept(self.invoke("publish"))
        self.assertTrue(self.calls())
        for call in self.calls():
            self.assertTrue(call[1].startswith("v0.0.0-canary-"))

    def test_refuse_a_non_canary_version(self):
        result = self.run_script("python3", "-B", "-c",
                                 "import sys; sys.path.insert(0, '.github/scripts'); import canary; "
                                 "canary.publish(66, sys.argv[1], '1.0.0', 'owner/tonic')", self.sha)
        self.reject(result, "refusing to publish v1.0.0")
        self.assertEqual(self.calls(), [])

    def test_changed_handoff(self):
        self.prepare()
        self.accept(self.invoke())
        next((self.repo / "canary/packages").iterdir()).write_bytes(b"wrong")
        self.reject(self.invoke("publish"), "not the file that was checked")
        self.assertEqual(self.calls(), [])


if __name__ == "__main__":
    unittest.main()
