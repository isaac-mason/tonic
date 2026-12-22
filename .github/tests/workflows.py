#!/usr/bin/env python3
import copy
import json
import re
import subprocess
import sys
import unittest
from pathlib import Path

GITHUB = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(GITHUB / "scripts"))
sys.dont_write_bytecode = True
from provenance import BUILDERS

LOCAL = "./.github/workflows/"
ENTRIES = (("stage1.yml", {}), ("stage2.yml", {"practice": False}), ("stage2.yml", {"practice": True}), ("check.yml", {}))


def load(path):
    try:
        import yaml
    except ImportError:
        text = subprocess.run(["ruby", "-ryaml", "-rjson", "-e", "puts JSON.generate(YAML.load_file(ARGV[0]))", path],
                              check=True, stdout=subprocess.PIPE, encoding="utf-8").stdout
        return json.loads(text)
    return yaml.safe_load(path.read_text(encoding="utf-8"))


def resolve(value, scope):
    if isinstance(value, dict):
        return {key: resolve(item, scope) for key, item in value.items()}
    if isinstance(value, list):
        return [resolve(item, scope) for item in value]
    if not isinstance(value, str):
        return value
    value = re.sub(r"\$\{\{ *inputs\.practice && '([^']*)' \|\| '([^']*)' *\}\}",
                   lambda match: match[1 if str(scope.get("inputs.practice")) == "True" else 2], value)
    return re.sub(r"\$\{\{ *((?:matrix|inputs)\.[\w-]+) *\}\}",
                  lambda match: str(scope.get(match[1], match[0])), value)


def runs(step, scope):
    condition = str(step.get("if", ""))
    match = re.search(r"(!?)endsWith\(inputs\.host, '([^']+)'\)", condition)
    return not match or str(scope["inputs.host"]).endswith(match[2]) != bool(match[1])


def expand(documents, name, inputs, prefix="", outer=frozenset()):
    jobs, instances = documents[name]["jobs"], {}
    result = {}

    def visit(job_id, active=()):
        if job_id in active:
            raise ValueError(f"{name}: jobs {' -> '.join((*active, job_id))} form a cycle")
        if job_id in instances:
            return instances[job_id]
        job = jobs[job_id]
        needs = job.get("needs") or []
        before = set(outer)
        for need in [needs] if isinstance(needs, str) else needs:
            before |= visit(need, (*active, job_id))
        ends = set()
        for row in job.get("strategy", {}).get("matrix", {}).get("include", [{}]):
            scope = {f"matrix.{key}": value for key, value in row.items()}
            scope.update({f"inputs.{key}": value for key, value in inputs.items()})
            key = prefix + job_id + (f"[{row['host']}]" if "host" in row else "")
            uses = job.get("uses", "")
            if uses.startswith(LOCAL):
                called = expand(documents, uses[len(LOCAL):], resolve(job.get("with", {}), scope), key + "/", before)
                result.update(called)
                ends |= set(called)
            else:
                result[key] = {"before": before, "scope": scope, "job": resolve(job, scope),
                               "steps": [resolve(step, scope) for step in job["steps"] if runs(step, scope)]}
                ends.add(key)
        instances[job_id] = ends | before
        return instances[job_id]

    for job_id in jobs:
        visit(job_id)
    return result


def artifacts(job, action):
    return [step["with"] for step in job["steps"] if step.get("uses", "").startswith(f"actions/{action}-artifact@")]


def faults(documents):
    found = []
    for name, document in documents.items():
        for job in document.get("jobs", {}).values():
            earlier, keeps_going = set(), False
            for step in job.get("steps", []):
                uses = step.get("uses", "")
                condition = str(step.get("if", ""))
                always = re.search(r"\b(always|cancelled|failure)\(\)", condition)
                if keeps_going and not always and uses.startswith("actions/upload-artifact@"):
                    found.append(f"{name}: a failed check drops the upload of {step['with']['name']}")
                keeps_going = keeps_going or bool(always)
                for used in re.findall(r"\bsteps\.([\w-]+)", condition):
                    if used not in earlier:
                        found.append(f"{name}: a condition reads {used}, which is no earlier step")
                earlier.add(step.get("id"))
                if uses.startswith("actions/") and not uses.endswith("@v4"):
                    found.append(f"{name}: {uses} is not at v4")
    runners = {row["host"]: row["runner"] for row in documents["test.yml"]["jobs"]["test"]["strategy"]["matrix"]["include"]}
    if set(runners) != set(BUILDERS):
        found.append("test.yml: not every host is tested")
    for name, inputs in ENTRIES:
        try:
            jobs = expand(documents, name, inputs)
        except ValueError as error:
            found.append(str(error))
            continue
        producers = {}
        if inputs.get("practice"):
            for key, job in jobs.items():
                for upload in artifacts(job, "upload"):
                    if re.match("(raw|tonic)-", upload["name"]):
                        found.append(f"{name}: {key} uploads {upload['name']} from a practice build")
        for key, job in jobs.items():
            for step in job["steps"]:
                options = step.get("with", {})
                if step.get("uses", "").startswith("actions/checkout@") and "repository" not in options and \
                        options.get("ref") != "${{ github.sha }}":
                    found.append(f"{name}: {key} does not check out the dispatched commit")
            for upload in artifacts(job, "upload"):
                if upload["name"] in producers:
                    found.append(f"{name}: {key} and {producers[upload['name']]} both upload {upload['name']}")
                producers[upload["name"]] = key
                if "if-no-files-found" not in upload and not upload["name"].startswith("bootstrap-log-"):
                    found.append(f"{name}: {upload['name']} may be uploaded empty")
        for key, job in jobs.items():
            for download in artifacts(job, "download"):
                pattern = re.escape(download.get("name") or download["pattern"]).replace(r"\*", ".*")
                matches = [artifact for artifact in producers if re.fullmatch(pattern, artifact)]
                if not matches or any(producers[artifact] not in job["before"] for artifact in matches):
                    found.append(f"{name}: {key} downloads {pattern}, which no earlier job uploads")
    try:
        found += chain_faults(expand(documents, "stage2.yml", {}), runners)
    except ValueError:
        pass
    return found


def chain_faults(jobs, runners):
    found, hosts = [], []
    for key, job in jobs.items():
        host = job["scope"].get("inputs.host")
        if not host:
            continue
        others = [other for other in job["before"] if jobs[other]["scope"].get("inputs.host") not in (None, host)]
        if others:
            found.append(f"stage2.yml: {key} waits for {others}")
        if not host.endswith("-macos") and "mac_tools" in job["before"]:
            found.append(f"stage2.yml: {key} waits for mac_tools")
        if job["job"].get("name", "").startswith("build ("):
            hosts.append(host)
            builder, target = BUILDERS.get(host, (None, None))
            if (job["scope"]["inputs.builder"], job["scope"]["inputs.target"]) != (builder, target):
                found.append(f"stage2.yml: {key} is not built for {target} on {builder}")
            if job["job"]["runs-on"] != runners.get(builder):
                found.append(f"stage2.yml: {key} is not built on {runners.get(builder)}")
            seeds = [step["with"]["host"] for step in job["steps"] if step.get("uses") == "./.github/actions/seed"]
            if seeds != [builder]:
                found.append(f"stage2.yml: {key} is built by {seeds}")
        for step in job["steps"]:
            if step.get("uses") == "./.github/actions/test-host" and job["job"]["runs-on"] != runners.get(host):
                found.append(f"stage2.yml: {key} is not tested on {runners.get(host)}")
            if step.get("uses") == "./.github/actions/test-host" and step["with"].get("keep-going") != "true":
                found.append(f"stage2.yml: {key} stops at the first failed phase")
    if sorted(hosts) != sorted(BUILDERS):
        found.append(f"stage2.yml: builds {sorted(hosts)}")
    if any(not re.search("(mac|host)", key) for key in jobs["compare"]["before"] if key != "mac_tools") or \
            sum(key.endswith("/test") for key in jobs["compare"]["before"]) != len(BUILDERS):
        found.append("stage2.yml: compare does not wait for every host")
    return found


class Workflows(unittest.TestCase):
    def setUp(self):
        self.documents = {path.name: load(path) for path in sorted((GITHUB / "workflows").glob("*.yml"))}

    def reject(self, message, change):
        broken = copy.deepcopy(self.documents)
        change(broken, {name: document["jobs"] for name, document in broken.items()})
        self.assertIn(message, "\n".join(faults(broken)))

    def test_current(self):
        self.assertEqual(faults(self.documents), [])

    def test_order(self):
        self.reject("form a cycle", lambda _, jobs: jobs["stage2-host.yml"]["build"].update(needs="test"))
        self.reject("which no earlier job uploads", lambda _, jobs: jobs["stage2-host.yml"]["test"].update(needs="build"))
        self.reject("waits for mac_tools", lambda _, jobs: jobs["stage2.yml"]["host"].update(needs="mac_tools"))
        self.reject("waits for [", lambda _, jobs: jobs["stage2.yml"]["host"].update(needs="mac"))
        self.reject("compare does not wait", lambda _, jobs: jobs["stage2.yml"]["compare"].update(needs="mac"))

    def test_artifacts(self):
        def upload(name, change):
            def edit(_, jobs):
                step = next(step for step in jobs["stage2-host.yml"]["build"]["steps"]
                            if step.get("with", {}).get("name", "").endswith("raw-${{ inputs.host }}"))
                step["with"][name] = change
            return edit
        self.reject("both upload raw-tonic", upload("name", "raw-tonic"))
        self.reject("downloads raw", upload("name", "row-${{ inputs.host }}"))

        def drop(_, jobs):
            for step in jobs["stage2-host.yml"]["package"]["steps"]:
                step.get("with", {}).pop("if-no-files-found", None)
        self.reject("may be uploaded empty", drop)

        def unmarked(_, jobs):
            for job in jobs["stage2-host.yml"].values():
                for step in job["steps"]:
                    if "practice" in step.get("with", {}).get("name", ""):
                        step["with"]["name"] = "tonic-${{ inputs.host }}"
        self.reject("from a practice build", unmarked)

    def test_hosts(self):
        def row(job, index, **changes):
            return lambda _, jobs: jobs["stage2.yml"][job]["strategy"]["matrix"]["include"][index].update(changes)
        self.reject("is not built for", row("host", 0, target="aarch64-linux"))
        self.reject("is not built on", row("host", 0, runner="ubuntu-24.04"))
        self.reject("is not tested on", row("mac", 1, test="macos-15"))
        self.reject("stage2.yml: builds", lambda _, jobs: jobs["stage2.yml"]["host"]["strategy"]["matrix"]["include"].pop())
        self.reject("not every host", lambda _, jobs: jobs["test.yml"]["test"]["strategy"]["matrix"]["include"].pop())

        def seed(_, jobs):
            for step in jobs["stage2-host.yml"]["build"]["steps"]:
                if step.get("uses") == "./.github/actions/seed":
                    step["with"]["host"] = "${{ inputs.host }}"
        self.reject("is built by", seed)

    def test_keep_going(self):
        def edit(value):
            def change(_, jobs):
                for step in jobs["stage2-host.yml"]["test"]["steps"]:
                    if step.get("uses") == "./.github/actions/test-host":
                        step["with"]["keep-going"] = value
            return change
        self.reject("stops at the first failed phase", edit("false"))
        self.reject("stops at the first failed phase", edit("${{ inputs.practice }}"))

    def test_uploads_after_failures(self):
        def edit(action):
            def change(_, jobs):
                steps = jobs["build.yml"]["build"]["steps"]
                action(steps, next(step for step in steps if step.get("with", {}).get("name") == "tonic-${{ matrix.cross }}"))
            return change
        self.reject("drops the upload of tonic-${{ matrix.cross }}", edit(lambda _, upload: upload.pop("if")))
        self.reject("reads cross, which is no earlier step",
                    edit(lambda steps, _: next(step for step in steps if step.get("id") == "cross").pop("id")))

    def test_pins(self):
        def step(**changes):
            return lambda _, jobs: jobs["stage2-host.yml"]["test"]["steps"][0].update(changes)
        self.reject("is not at v4", step(uses="actions/checkout@v3"))
        self.reject("does not check out the dispatched commit", step(**{"with": {}}))


if __name__ == "__main__":
    unittest.main()
