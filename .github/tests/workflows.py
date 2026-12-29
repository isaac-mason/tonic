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
from provenance import BUILDERS, SKIPPED, parts_in

LOCAL = "./.github/workflows/"
WHOLE = {"needs": "build", "if": "${{ inputs.link == 'keep' && !endsWith(inputs.host, '-windows') }}", "uses": "./.github/workflows/host-build.yml",
         "with": {"host": "${{ inputs.host }}", "target": "${{ inputs.target }}", "link": "keep"}}
ONLY_NATIVE = "${{ !cancelled() && contains(fromJSON('[\"x86_64-linux\", \"aarch64-linux\", \"aarch64-macos\"]'), inputs.host) }}"
NATIVE = {"x86_64-linux", "aarch64-linux", "aarch64-macos"}
ENTRIES = (("stage1.yml", {}), ("stage2.yml", {"practice": False}), ("stage2.yml", {"practice": True}), ("check.yml", {}),
           ("landing.yml", {}))


ORDER = {
    "build": ("verify-run", "verify-reference.sh", "profiles/$TONIC_TARGET.txt", "./.github/actions/seed", "llvm-tools.sh",
              './cross "$TONIC_TARGET"', "write-raw", "raw-HOST.json", ("headers-HOST.tar", None)),
    "package": ("raw-HOST", "package.sh", "tonic-HOST"),
    "test": ("verify-reference.sh", "tonic-HOST", ("headers-HOST", None), "verify-release.sh", "steps.verify.outputs.tonic",
             ("$RUNNER_TEMP/headers", None), "./.github/actions/test-host"),
}
ORDER["features"] = ORDER["test"]
PARTS = {"test": "results-HOST", "features": "results-HOST-features"}
CHECKED_PARTS = PARTS | {"pieces": "results-HOST-pieces"}
WINDOWS_PARTS = CHECKED_PARTS | {"builds": "results-HOST-builds", "real": "results-HOST-real"}
RESULTS = "results-${{ inputs.host }}${{ matrix.part != 'test' && format('-{0}', matrix.part) || '' }}"
COMPARED = {
    "stage2.yml": ("update-failures.sh", "test_scoreboard.py", "results-*", "join_results.py results features", "ci.sh collect", "bar.sh --summary --live",
                   "cores-*", "compare-digests.sh", "coverage.py results --strict", "require-chains.sh"),
    "compare.yml": ("update-failures.sh", "test_scoreboard.py", "results-*", "join_results.py results features pieces", "compare-digests.sh",
                    "coverage.py results --strict"),
}
TESTED = {
    "host": "HOST",
    "tonic": "${{ steps.install.outputs.tonic }}",
    "archive": "${{ steps.verify.outputs.archive }}",
    "results": "results",
    "clang-run-id": "${{ inputs.clang-run-id }}",
    "windows-clang-run-id": "${{ inputs.windows-clang-run-id }}",
    "compare-link": "${{ inputs.compare-link }}",
    "control": "control/control-HOST.tar",
    "bar-strict-update": "true",
}

# The steps of a full run that may be left out, and when each one runs.
CONDITIONS = {
    ("machine-build.yml", "build", "Free disk space"): "runner.os == 'Linux'",
    ("machine-build.yml", "build", "Unpack the prebuilt LLVM"): "inputs.llvm == 'prebuilt'",
    ("machine-build.yml", "build", "bootstrap-log-${{ inputs.host }}"): "always()",
    ("machine-build.yml", "build", "Keep the LLVM build for later pushes"): "${{ !cancelled() && inputs.llvm == 'build' }}",
    ("machine-build.yml", "build", "llvm-${{ inputs.host }}"): "${{ !cancelled() && inputs.llvm == 'build' }}",
    ("machine-build.yml", "build", "Check compiler defaults and response files"): "${{ !cancelled() && steps.bootstrap.outcome == 'success' }}",
    ("machine-build.yml", "build", "Load a Clang frontend plugin"): "${{ !cancelled() && runner.os == 'macOS' && steps.bootstrap.outcome == 'success' }}",
    ("machine-build.yml", "build", "Package"): "${{ !cancelled() && steps.bootstrap.outcome == 'success' }}",
    ("machine-build.yml", "build", "tonic-${{ inputs.host }}"): "${{ !cancelled() && steps.bootstrap.outcome == 'success' }}",
    ("machine-build.yml", "build", "Cross-compile for ${{ inputs.cross }}"): "${{ !cancelled() && steps.bootstrap.outcome == 'success' }}",
    ("machine-build.yml", "build", "tonic-${{ inputs.cross }}"): "${{ !cancelled() && steps.cross.outcome == 'success' }}",
    ("machine-build.yml", "build", "Keep the cross-built LLVM for later pushes"): "${{ !cancelled() && inputs.llvm == 'build' }}",
    ("machine-build.yml", "build", "llvm-cross-${{ inputs.cross }}"): "${{ !cancelled() && inputs.llvm == 'build' }}",
    ("host-build.yml", "build", "Fetch the tonic that this run tests"): "inputs.link == 'keep'",
    ("host-build.yml", "build", "Take the linked objects of an earlier run on main"): "inputs.link == 'reuse'",
    ("host-build.yml", "build", "tonic-${{ inputs.host }}"): "inputs.link != 'keep'",
    ("host-build.yml", "build", "Keep the linked objects for later runs"): "${{ inputs.link == 'keep' && !endsWith(inputs.host, '-windows') }}",
    ("host-build.yml", "build", "Compare it with the tonic that this run tests"): "inputs.link == 'keep'",
    ("bootstrap.yml", "bootstrap", "Load a Clang frontend plugin"): "${{ !cancelled() && runner.os == 'macOS' }}",
    ("native.yml", "test", "Load a Clang frontend plugin"): "${{ !cancelled() && runner.os == 'macOS' }}",
    ("test-host.yml", "test", "Test LLVM tool extraction on Windows"): "inputs.host == 'x86_64-windows' && matrix.part == 'test'",
    ("test-host.yml", "test", "Fetch the LLVM sources"): "matrix.part == 'test'",
    ("test-host.yml", "test", "Report"): "always() && steps.fetch.outcome == 'success'",
    ("test-host.yml", "test", RESULTS): "always() && steps.fetch.outcome == 'success'",

    ("sources.yml", "sources", "Fetch the LLVM that this run built"): "inputs.llvm == 'build'",
    ("sources.yml", "sources", "Unpack the prebuilt LLVM"): "inputs.llvm == 'prebuilt'",
    ("host.yml", "windows-pieces", "Build pieces under another environment"): "${{ !cancelled() && steps.fetch.outcome == 'success' }}",
    ("host.yml", "windows-pieces", "Change the files that sanitizer libraries link"): "${{ !cancelled() && steps.fetch.outcome == 'success' }}",
}


TESTED_RUN = "${{ github.event.workflow_run.id || inputs.run-id }}"
TESTED_COMMIT = "${{ needs.tested.outputs.commit }}"
AFTER_TESTED = "${{ !cancelled() && needs.tested.result == 'success' }}"
# macs.yml runs every test that the Macs leave out of main's long run, on the compilers of that run.
MACS = {
    "aarch64": {"name": "aarch64-macos", "needs": "tested", "uses": "./.github/workflows/test-host.yml", "with": {
        "host": "aarch64-macos", "runner": "macos-15", "run-id": TESTED_RUN, "commit": TESTED_COMMIT, "parallel": 1}},
    "x86_64": {"name": "x86_64-macos", "needs": "tested", "uses": "./.github/workflows/test-host.yml", "with": {
        "host": "x86_64-macos", "runner": "macos-15-intel", "run-id": TESTED_RUN, "commit": TESTED_COMMIT, "parallel": 1}},
    "pieces": {"name": "aarch64-macos", "needs": ["tested", "aarch64"], "if": AFTER_TESTED,
               "uses": "./.github/workflows/changed-inputs.yml",
               "with": {"host": "aarch64-macos", "runner": "macos-15", "commit": TESTED_COMMIT}},
    "compare": {"needs": ["tested", "aarch64", "x86_64"], "if": AFTER_TESTED, "uses": "./.github/workflows/compare.yml",
                "with": {"run-id": TESTED_RUN, "commit": TESTED_COMMIT}},
}
# What makes a run test less than the whole, or test another commit than its own, and who may ask for it.
NARROWER = {
    ("scope", "host.yml", "test"): "${{ endsWith(inputs.host, '-macos') && 'own' || 'all' }}",
    ("own", "hosts.yml", "compare"): "aarch64-macos x86_64-macos",
}


def text(step):
    return "\n".join(str(value) for value in (step.get("uses", ""), step.get("run", ""), *step.get("with", {}).values()))


def load(path):
    try:
        import yaml
        document = yaml.safe_load(path.read_text(encoding="utf-8"))
    except ImportError:
        document = json.loads(subprocess.run(
            ["ruby", "-ryaml", "-rjson", "-e", "puts JSON.generate(YAML.load_file(ARGV[0]))", path],
            check=True, stdout=subprocess.PIPE, encoding="utf-8").stdout)
    document["on"] = document.pop(True, None) or document.pop("true", None)
    return document


def resolve(value, scope):
    if isinstance(value, dict):
        return {key: resolve(item, scope) for key, item in value.items()}
    if isinstance(value, list):
        return [resolve(item, scope) for item in value]
    if not isinstance(value, str):
        return value
    if value == RESULTS and "matrix.part" in scope:
        value = WINDOWS_PARTS.get(scope["matrix.part"], "").replace("HOST", "${{ inputs.host }}")
    value = re.sub(r"\$\{\{ *inputs\.practice && '([^']*)' \|\| '([^']*)' *\}\}",
                   lambda match: match[1 if str(scope.get("inputs.practice")) == "True" else 2], value)
    return re.sub(r"\$\{\{ *((?:matrix|inputs)\.[\w-]+) *\}\}",
                  lambda match: str(scope.get(match[1], match[0])), value)


def runs(step, scope):
    condition = str(step.get("if", ""))
    if condition == "inputs.link != 'keep'":
        return scope.get("inputs.link") != "keep"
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
        if job.get("if") == "inputs.wanted" and inputs.get("wanted", True) is False:
            instances[job_id] = before
            return before
        given = {f"inputs.{key}": value for key, value in inputs.items()}
        matrix = job.get("strategy", {}).get("matrix", {})
        rows = [{"part": part} for part in parts_in(f"  part: {matrix['part']}", inputs["host"])] if "part" in matrix else \
            matrix.get("include", [{}])
        for row in resolve(rows, given):
            scope = {f"matrix.{key}": value for key, value in row.items()} | given
            key = prefix + row.get("part", job_id) + (f"[{row['host']}]" if "host" in row else "")
            uses = job.get("uses", "")
            if uses.startswith(LOCAL):
                called = expand(documents, uses[len(LOCAL):], resolve(job.get("with", {}), scope), key + "/", before)
                result.update(called)
                ends |= set(called)
            else:
                result[key] = {"before": before, "scope": scope, "job": resolve(job, scope),
                               "steps": [resolve(step, scope) for step in job.get("steps", []) if runs(step, scope)]}
                ends.add(key)
        instances[job_id] = ends | before
        return instances[job_id]

    for job_id in jobs:
        visit(job_id)
    return result


def artifacts(job, action):
    return [step["with"] for step in job["steps"] if step.get("uses", "").startswith(f"actions/{action}-artifact@")]


def unpinned(name, value):
    if isinstance(value, list):
        return [fault for item in value for fault in unpinned(name, item)]
    if not isinstance(value, dict):
        return []
    found = [fault for item in value.values() for fault in unpinned(name, item)]
    uses = value.get("uses")
    if isinstance(uses, str) and not uses.startswith("./") and not re.fullmatch(r"[^@]+@[0-9a-f]{40}", uses):
        found.append(f"{name}: {uses} is not pinned to a commit")
    return found


def faults(documents):
    found = landing_faults(documents) + stored_faults(documents) + sweep_faults(documents) + full_run_faults(documents) + macs_faults(documents)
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
        found += unpinned(name, document)
    runners = {row["host"]: row["runner"] for row in documents["test.yml"]["jobs"]["test"]["strategy"]["matrix"]["include"]}
    if set(runners) != set(BUILDERS):
        found.append("test.yml: not every host is tested")
    rows = documents["faults.yml"]["jobs"]["host"]["strategy"]["matrix"]["include"]
    if {row["host"]: row["runner"] for row in rows} != runners:
        found.append("faults.yml: not every host puts its faults back")
    built = {row["host"]: row["target"] for row in all_hosts(documents)}
    if {row["host"]: row["target"] for row in rows if row["target"]} != {host: built[host] for host in built if host not in NATIVE}:
        found.append("faults.yml: a cross-built host is not built as hosts.yml builds it")
    if built != {host: target for host, (_, target) in BUILDERS.items()}:
        found.append("hosts.yml: not every host is built for its own target")
    for name, document in documents.items():
        for job_id, job in document.get("jobs", {}).items():
            chooses = {"wanted", "hosts", "leave"} & set(job.get("with", {}))
            if chooses and (name, job_id) not in (("test.yml", "test"), ("test.yml", "compare")):
                found.append(f"{name}: {job_id} may leave out a host")
    if documents["test.yml"]["on"]["workflow_dispatch"]["inputs"]["hosts"].get("default") != "" or \
            "hosts" in documents["test.yml"]["on"]["workflow_call"]["inputs"]:
        found.append("test.yml: leaves out a host without being asked")
    found += release_faults(documents)
    training = documents["profile.yml"]["jobs"]["build"]["steps"]
    order = [next((index for index, step in enumerate(training) if wanted in text(step)), -1)
             for wanted in ("verify-run", "llvm-tools.sh", "./cross", "tools/train.sh")]
    if -1 in order or order != sorted(order):
        found.append("profile.yml: trains without checking its stage 1 run and taking its tools")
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
                for line in step.get("run", "").splitlines():
                    if re.match(r"\s*tar -cf \"?(tonic|raw)-", line) and not re.search(r"/out\"? \.$", line):
                        found.append(f"{name}: {key} packages less than the whole output folder")
                options = step.get("with", {})
                if step.get("uses", "").startswith("actions/checkout@") and "repository" not in options and \
                        options.get("ref") not in ("${{ github.sha }}", "${{ inputs.commit || github.sha }}"):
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
        if name != "stage2.yml":
            found += machine_faults(name, jobs, runners, {
                (host, part) for host in BUILDERS
                for part in ([None] if name == "landing.yml" else WINDOWS_PARTS if host.endswith("-windows") else CHECKED_PARTS)})
    try:
        found += chain_faults(expand(documents, "stage2.yml", {}), runners) + wiring_faults(documents)
    except ValueError:
        pass
    return found


def release_faults(documents):
    found = []
    for name, document in documents.items():
        for job_id, job in document.get("jobs", {}).items():
            if (name, job_id) not in (("release.yml", "publish"), ("canary.yml", "publish")) and any(
                    re.search(r"gh release (create|edit|upload|delete)", text(step)) for step in job.get("steps", [])):
                found.append(f"{name}: {job_id} may publish")
    jobs = documents["release.yml"]["jobs"]
    checked = [step for step in jobs["verify"]["steps"] if "release.py plan" in text(step) and "if" not in step]
    if not checked or "if" in jobs["verify"] or not text(checked[0]).startswith("\nset -o pipefail\n"):
        found.append("release.yml: does not require every job to have passed")
    publish = jobs["publish"]
    if publish.get("needs") != "verify" or publish.get("environment") != "release" or publish.get("if") != "inputs.publish":
        found.append("release.yml: publishes without the checks or without being asked")
    if documents["release.yml"]["on"]["workflow_dispatch"]["inputs"]["publish"].get("default") is not False:
        found.append("release.yml: publishes by default")
    steps = [text(step) for step in publish["steps"] if "if" not in step and not step.get("continue-on-error")]
    order = [next((index for index, step in enumerate(steps) if wanted in step), -1)
             for wanted in ("release.py approved", "check-files plan.json packages", "gh release create",
                            "check-files plan.json uploaded", "--draft=false")]
    if -1 in order or order != sorted(order) or "--draft" not in steps[order[2]]:
        found.append("release.yml: uploads before the owner has approved, or publishes unchecked files")
    return found


def part_faults(name, key, job, host, part):
    options = next(step["with"] for step in job["steps"] if step.get("uses") == "./.github/actions/test-host")
    uploads = [upload["name"] for upload in artifacts(job, "upload")]
    if job["job"].get("name") != part or options.get("part") != part or uploads != [WINDOWS_PARTS.get(part, "").replace("HOST", host)]:
        return [f"{name}: {key} runs {options.get('part')!r} as {job['job'].get('name')!r} and uploads {uploads}"]
    return []


def machine_faults(name, jobs, runners, wanted):
    found, tested = [], {}
    producers = {upload["name"]: key for key, job in jobs.items() for upload in artifacts(job, "upload")}
    for key, job in jobs.items():
        if any(step.get("uses") == "./.github/actions/test-host" for step in job["steps"]):
            host, part = job["scope"]["inputs.host"], job["scope"].get("matrix.part")
            tested[host, part] = key
            found += part_faults(name, key, job, host, part) if part else []
            builder = producers.get(f"tonic-{host}")
            before = job["before"] - {"plan"} if name == "landing.yml" else job["before"]
            if name == "check.yml" and host in NATIVE:
                before = before - {"build/scripts/scripts"}
            if before != {builder}:
                found.append(f"{name}: {key} waits for {sorted(job['before'])}, not only for {builder}")
            if job["job"]["runs-on"] != runners.get(host):
                found.append(f"{name}: {key} is not tested on {runners.get(host)}")
            fetched = any('provenance.py fetch "$GITHUB_RUN_ID" "tonic-' in text(step) for step in job["steps"])
            if job["scope"].get("inputs.run-id") != "${{ github.run_id }}" and not fetched:
                found.append(f"{name}: {key} does not test this run")
    if set(tested) != wanted:
        found.append(f"{name}: tests {sorted(tested, key=str)}")
    if any(not set(tested.values()) <= job["before"] for job in jobs.values()
           if any("compare-digests.sh" in text(step) for step in job["steps"])):
        found.append(f"{name}: compare does not wait for every host")
    return found


def landing_faults(documents):
    found = []
    check, landing = documents["check.yml"], documents["landing.yml"]
    push = "github.event_name == 'push'"
    concurrency = check["concurrency"]
    if concurrency.get("group") != f"${{{{ github.workflow }}}}-${{{{ {push} && 'main' || github.event.pull_request.number || github.sha }}}}" or \
            concurrency.get("cancel-in-progress") != "${{ github.event_name == 'pull_request' }}":
        found.append("check.yml: main's long runs are not one at a time, to their end")
    build, pieces = check["jobs"]["build"], check["jobs"]["pieces"]
    if any(key in job for job in (build, pieces) for key in ("if", "needs")) or \
            set(check["jobs"]) != {"build", "pieces"}:
        found.append("check.yml: main's long run may leave something out")
    for name, document in documents.items():
        for job_id, job in document["jobs"].items():
            link = job.get("with", {}).get("link")
            if link not in (None, "${{ inputs.link }}") and (name, job_id, link) not in (
                    ("check.yml", "build", f"${{{{ {push} && 'keep' || 'whole' }}}}"), ("landing-machine.yml", "build", "reuse"),
                    ("host.yml", "build", "${{ inputs.link == 'keep' && 'reuse' || inputs.link }}"), ("host.yml", "whole", "keep")):
                found.append(f"{name}: {job_id} may link what another run linked, or keep the objects of another branch")
    jobs = landing["jobs"]
    if set(jobs) != {"plan", "scripts", "bootstrap", "machine", "land"} or jobs["plan"]["outputs"] != {"jobs": "${{ steps.plan.outputs.jobs }}"}:
        found.append("landing.yml: unexpected jobs or plan outputs")
    for job_id, workflow in (("scripts", "scripts.yml"), ("bootstrap", "bootstrap.yml"), ("machine", "landing-machine.yml")):
        job = jobs[job_id]
        if job.get("needs") != "plan" or "if" in job or job.get("uses") != LOCAL + workflow or job.get("continue-on-error"):
            found.append(f"landing.yml: {job_id} does not follow the plan")
    if documents["test-host.yml"]["on"]["workflow_call"]["inputs"]["wanted"].get("default") is not True or \
            documents["compare.yml"]["on"]["workflow_call"]["inputs"]["hosts"].get("default") != "":
        found.append("a full run may leave out a host by default")
    gate = 'landing.py gate "$REPAIRS"'
    if 'landing.py plan origin/main "$GITHUB_OUTPUT"' not in text(jobs["plan"]["steps"][-1]) or \
            any(jobs[job_id]["env"].get("REPAIRS") != "${{ inputs.repairs }}" for job_id in ("plan", "land")):
        found.append("landing.yml: missing plan or repair input")
    if gate not in text(jobs["plan"]["steps"][1]) or "if" in jobs["plan"] or any("if" in step for step in jobs["plan"]["steps"]):
        found.append("landing.yml: starts on a red main")
    land = jobs["land"]
    wanted = " ".join(f"${{{{ needs.{job_id}.result }}}}" for job_id in jobs if job_id != "land")
    if land.get("needs") != [job_id for job_id in jobs if job_id != "land"] or land.get("if") != "${{ always() }}" or \
            land["env"].get("RESULTS") != wanted or \
            gate not in text(land["steps"][-1]) or 'landing.py plan origin/main /dev/null' not in text(land["steps"][-1]) or \
            land["steps"][0]["with"].get("fetch-depth") != 0 or "if" in land["steps"][-1]:
        found.append("landing.yml: may land without every result")
    hosts = documents["hosts.yml"]["jobs"]
    faster = {"needs": "scripts", "if": "${{ !cancelled() }}", "strategy": hosts["faster"]["strategy"]}
    if hosts["faster"] != hosts["machine"] | faster or any(hosts[job_id]["strategy"].get("fail-fast") is not False for job_id in ("machine", "faster")):
        found.append("hosts.yml: tests the faster hosts in another way")
    if landing["jobs"]["bootstrap"]["strategy"] != hosts["bootstrap"]["strategy"] or \
            landing["jobs"]["machine"]["strategy"].get("fail-fast") is not False or \
            sorted(machines(documents, "landing.yml")["include"], key=str) != sorted(all_hosts(documents), key=str) or \
            {row["host"] for row in jobs["bootstrap"]["strategy"]["matrix"]["include"]} != NATIVE:
        found.append("landing.yml: leaves out a host")
    sources = "contains(matrix.phases, 'cache-programs') || contains(matrix.phases, 'upstream-driver')"
    conditions = []
    for name in ("landing.yml", "landing-machine.yml", "landing-host.yml", "host-build.yml", "bootstrap.yml", "native.yml"):
        for job_id, job in documents[name]["jobs"].items():
            allowed = ONLY_NATIVE if (name, job_id) == ("landing-machine.yml", "native") else "${{ !cancelled() }}"
            if name != "landing.yml" and job.get("if", "${{ !cancelled() }}") != allowed:
                found.append(f"{name}: {job_id} may be left out")
            if any(part.get("continue-on-error") for part in [job, *job.get("steps", [])]):
                found.append(f"{name}: {job_id} stays green after a failure")
            conditions += [(name, step_name(step), step["if"]) for step in job.get("steps", []) if "if" in step]
    if conditions != [("landing-host.yml", "Fetch the LLVM sources", sources),
                      *((name, step, CONDITIONS[name, job_id, step]) for name, job_id, step in CONDITIONS if name == "host-build.yml"),
                      ("bootstrap.yml", "Restore the files outside the stage 1 inputs", "${{ !cancelled() }}"),
                      ("bootstrap.yml", "Load a Clang frontend plugin", CONDITIONS["bootstrap.yml", "bootstrap", "Load a Clang frontend plugin"]),
                      ("bootstrap.yml", "Compile every source for Windows", "${{ !cancelled() }}"),
                      ("native.yml", "Load a Clang frontend plugin", CONDITIONS["native.yml", "test", "Load a Clang frontend plugin"]),
                      ("native.yml", "Compile every source for Windows", "${{ !cancelled() }}")]:
        found.append(f"a landing leaves out steps: {conditions}")
    host = documents["landing-host.yml"]["jobs"]["test"]
    options = next((step["with"] for step in host["steps"] if step.get("uses") == "./.github/actions/test-host" and "if" not in step), {})
    if host["strategy"]["matrix"] != {"phases": "${{ fromJSON(inputs.jobs) }}"} or options.get("phases") != "${{ matrix.phases }}" or \
            (options.get("host"), options.get("stage")) != ("${{ inputs.host }}", "stage1") or \
            jobs["machine"]["with"].get("jobs") != "${{ needs.plan.outputs.jobs }}" or \
            documents["landing-machine.yml"]["jobs"]["test"]["with"].get("jobs") != "${{ toJSON(fromJSON(inputs.jobs)[inputs.host]) }}":
        found.append("landing-host.yml: does not run what the plan names")
    return found


def all_hosts(documents):
    return [row for job_id in ("machine", "faster") for row in documents["hosts.yml"]["jobs"][job_id]["strategy"]["matrix"]["include"]]


def machines(documents, name):
    return documents[name]["jobs"]["machine"]["strategy"]["matrix"]


def reached(documents, name):
    for job_id, job in documents[name]["jobs"].items():
        yield name, job_id, job
        if job.get("uses", "").startswith(LOCAL):
            yield from reached(documents, job["uses"][len(LOCAL):])


def step_name(step):
    return step.get("name") or step.get("with", {}).get("name") or step.get("uses", "").split("@")[0]


def full_run_faults(documents):
    found, conditions = [], {}
    for entry in ("check.yml", "stage1.yml"):
        for name, job_id, job in reached(documents, entry):
            needs = job.get("needs") or []
            if set([needs] if isinstance(needs, str) else needs) & {name.split(" / ")[-1] for name in SKIPPED}:
                found.append(f"{name}: {job_id} waits for a job that a full run skips")
            for step in [job, *job.get("steps", [])]:
                if step.get("continue-on-error"):
                    found.append(f"{name}: {job_id} stays green after a failure")
            allowed = {("host.yml", "windows-pieces"): "${{ !cancelled() && inputs.host == 'x86_64-windows' }}",
                       ("host.yml", "whole"): WHOLE["if"], ("host.yml", "native"): ONLY_NATIVE,
                       ("host.yml", "pins"): "${{ !cancelled() && inputs.host == 'x86_64-linux' }}", ("test-host.yml", "test"): "inputs.wanted"}.get((name, job_id), "${{ !cancelled() }}")
            if job.get("if") not in (None, allowed):
                found.append(f"{name}: a full run may leave out {job_id}")
            for step in job.get("steps", []):
                if step.get("if") not in (None, "${{ !cancelled() }}"):
                    if [step_name(other) for other in job["steps"]].count(step_name(step)) > 1:
                        found.append(f"{name}: {job_id} has two steps named {step_name(step)!r}")
                    conditions[name, job_id, step_name(step)] = step["if"]
    for key in sorted(conditions.keys() | CONDITIONS.keys()):
        if conditions.get(key) != CONDITIONS.get(key):
            found.append(f"{key[0]}: {key[2]!r} runs if {conditions.get(key)}, not if {CONDITIONS.get(key)}")
    if documents["check.yml"]["on"].get("push") != {"branches": ["main"]}:
        found.append("check.yml: a push to main may start no long run")
    if [documents["check.yml"]["jobs"][job_id].get("uses") for job_id in ("build", "pieces")] != [LOCAL + "hosts.yml", LOCAL + "pieces.yml"] or \
            "windows-pieces" not in documents["host.yml"]["jobs"] or documents["host.yml"]["jobs"].get("whole") != WHOLE:
        found.append("check.yml: main's long run leaves out a test")
    pieces = documents["pieces.yml"]["jobs"]["pieces"]
    if pieces.get("uses") != LOCAL + "changed-inputs.yml" or pieces.get("with") != {"host": "aarch64-linux", "runner": "ubuntu-24.04-arm"}:
        found.append("pieces.yml: leaves out the changed inputs")
    for name, job_id, command in (("pieces.yml", "compiler", "tests/cache-compiler.sh "), ("host.yml", "pins", "./update --check")):
        if command not in "".join(map(text, documents[name]["jobs"].get(job_id, {}).get("steps", []))):
            found.append(f"{name}: leaves out {job_id}")
    return found


def macs_faults(documents):
    found = []
    macs = documents["macs.yml"]
    green = "github.event.workflow_run.conclusion == 'success' && github.event.workflow_run.event == 'push'"
    if macs["on"] != {"workflow_run": {"workflows": ["check"], "types": ["completed"], "branches": ["main"]},
                      "workflow_dispatch": macs["on"]["workflow_dispatch"]} or \
            macs["concurrency"] != {"group": f"macs-${{{{ {green} && 'main' || github.run_id }}}}"} or \
            macs.get("run-name") != f"macs {TESTED_RUN}":
        found.append("macs.yml: does not follow each green long run of main")
    jobs = dict(macs["jobs"])
    tested = jobs.pop("tested")
    step = tested["steps"][-1]
    if tested.get("if") != f"github.event_name == 'workflow_dispatch' || {green}" or \
            tested.get("outputs") != {"commit": "${{ steps.tested.outputs.commit }}"} or \
            (step.get("id"), step["env"].get("RUN_ID")) != ("tested", TESTED_RUN) or \
            not text(step).startswith('\ncommit=$(python3 -B .github/scripts/provenance.py long-run "$RUN_ID")\necho "commit=$commit"') or \
            any("if" in step or step.get("continue-on-error") for step in tested["steps"]):
        found.append("macs.yml: may test compilers that main's long run did not pass")
    if jobs != MACS:
        found.append("macs.yml: leaves out a test, or tests something else")
    for name, document in documents.items():
        for job_id, job in document["jobs"].items():
            given = job.get("with", {})
            for option in ("scope", "own", "commit", "parallel"):
                if option in given and name != "macs.yml" and given[option] != NARROWER.get((option, name, job_id)):
                    found.append(f"{name}: {job_id} may test less, or another commit, by {option}")
            if "run-id" in given and job.get("uses") == LOCAL + "compare.yml" and name != "macs.yml":
                found.append(f"{name}: {job_id} takes results of another run")
    options = next(step["with"] for step in documents["test-host.yml"]["jobs"]["test"]["steps"] if step.get("uses") == "./.github/actions/test-host")
    defaults = {(name, option): documents[name]["on"]["workflow_call"]["inputs"][option].get("default")
                for name, option in (("test-host.yml", "scope"), ("test-host.yml", "commit"), ("compare.yml", "own"),
                                     ("compare.yml", "run-id"), ("compare.yml", "commit"), ("changed-inputs.yml", "commit"))}
    for name, job_id in (("test-host.yml", "test"), ("compare.yml", "compare"), ("changed-inputs.yml", "changed")):
        if documents[name]["jobs"][job_id]["steps"][0]["with"] != {"ref": "${{ inputs.commit || github.sha }}"}:
            found.append(f"{name}: does not test the commit it was given")
    if not any('fetch "$TESTED_RUN" "results-*" tested\nrm -r tested/results-*-macos*\nmv tested/results-* results/' in text(step)
               for step in documents["compare.yml"]["jobs"]["compare"]["steps"]):
        found.append("compare.yml: does not take the other hosts' results")
    if options.get("scope") != "${{ inputs.scope }}" or defaults.pop(("test-host.yml", "scope")) != "all" or set(defaults.values()) != {""}:
        found.append("a run tests less by default")
    compare = documents["compare.yml"]["jobs"]["compare"]
    joins = next((step for step in compare["steps"] if "join_results.py" in text(step)), {})
    if joins.get("env") != {"WINDOWS_PARTS": " ".join(part for part in WINDOWS_PARTS if part not in CHECKED_PARTS)}:
        found.append("compare.yml: may miss a part of a Windows host")
    if (compare["env"].get("OWN_TARGETS"), compare["env"].get("TESTED_RUN")) != ("${{ inputs.own }}", "${{ inputs.run-id }}"):
        found.append("compare.yml: does not compare what it was given")
    return found


def sweep_faults(documents):
    found = []
    main = "github.ref == 'refs/heads/main'"
    chosen = documents["faults.yml"]["jobs"]["host"]["with"]["chosen"]
    if chosen != f"${{{{ inputs.host == matrix.host || inputs.host == 'all' && {main} }}}}":
        found.append("faults.yml: every host may put its faults back outside main")
    for key, start in (("hosts", ""), ("compare", "!cancelled() && ")):
        if documents["targets.yml"]["jobs"][key].get("if") != f"${{{{ {start}inputs.all-hosts && {main} }}}}":
            found.append(f"targets.yml: {key} may run outside main")
    for name, asked in (("faults.yml", "inputs.host == 'all'"), ("targets.yml", "inputs.all-hosts")):
        refusal = documents[name]["jobs"].get("only-main", {})
        if refusal.get("if") != f"${{{{ {asked} && {main.replace('==', '!=')} }}}}" or "exit 1" not in text(refusal["steps"][-1]):
            found.append(f"{name}: leaves out what was asked for and stays green")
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
    if any(not re.search("(mac|host)", key) for key in jobs["compare"]["before"]) or \
            any(sum(key.endswith(f"/{part}") for key in jobs["compare"]["before"]) != len(BUILDERS) for part in PARTS):
        found.append("stage2.yml: compare does not wait for every host")
    return found


def stored_faults(documents):
    found = []
    building = "\n".join(text(step) for step in documents["host-build.yml"]["jobs"]["build"]["steps"])
    wanted = ("stored-compiler.sh build/stage1/out", "stored-llvm.sh aarch64-linux build/stage1/llvm", 'stored-llvm.sh "${{ inputs.host }}"', "stage1_inputs.py isolate", "./cross ")
    order = [building.find(part) for part in wanted]
    if -1 in order or order != sorted(order) or "prebuilt.sh" in building or "./bootstrap" in building:
        found.append("host-build.yml: builds with a compiler or an LLVM that llvm.txt does not name")
    build = documents["host-build.yml"]["jobs"]["build"]
    if [step.get("if") for step in build["steps"] if step.get("uses", "").startswith(("actions/cache/restore@", "actions/cache@"))] != ["inputs.link == 'reuse'"] or \
            build["env"].get("TONIC_LTO_CACHE") != "${{ inputs.link != 'whole' && format('{0}/build/lto', github.workspace) || '' }}":
        found.append("host-build.yml: may link what another run linked")
    steps = {step_name(step): text(step) for step in build["steps"]}
    if 'provenance.py fetch "$GITHUB_RUN_ID" "tonic-${{ inputs.host }}" "$RUNNER_TEMP/tested"' not in steps.get("Fetch the tonic that this run tests", "") or \
            steps.get("Compare it with the tonic that this run tests", "").strip() != \
            'diff -r --no-dereference "$RUNNER_TEMP/tested/tree" "build/cross/${{ inputs.target }}/out"':
        found.append("host-build.yml: main may test another tonic than one linked from nothing")
    for name in ("host.yml", "landing-machine.yml"):
        native = documents[name]["jobs"].get("native", {})
        if (native.get("uses"), native.get("needs"), native.get("if"), native.get("with")) != (
                LOCAL + "native.yml", "build", ONLY_NATIVE, {"host": "${{ inputs.host }}", "runner": "${{ inputs.runner }}"}):
            found.append(f"{name}: a compiler that ships misses the native tests")
    native = documents["native.yml"]["jobs"]["test"]
    for script in ("tests/defaults.sh dist/tree/tonic", "tests/response.sh dist/tree/tonic", "tests/plugin.sh dist/tree/tonic", "tests/windows-compile.py dist/tree/tonic"):
        if not any(script in text(step) for step in native["steps"]):
            found.append(f"native.yml: does not run {script}")
    jobs = documents["llvm.yml"]["jobs"]
    build, compare = jobs["build"], jobs["compare"]
    names = [step["with"]["name"] for step in build["steps"] if step.get("uses", "").startswith("actions/upload-artifact@")]
    if build["strategy"]["matrix"] != {"host": build["strategy"]["matrix"]["host"], "copy": ["first", "second"]} or \
            set(build["strategy"]["matrix"]["host"]) != set(BUILDERS) or \
            names != ["llvm-digest-${{ matrix.copy }}-${{ matrix.host }}", "llvm-release-${{ matrix.host }}"] or \
            compare.get("needs") != "build" or "if" in compare or \
            not text(compare["steps"][-1]).startswith("\ndiff -r first second\n") or "if" in compare["steps"][-1] or \
            any(part.get("continue-on-error") for job in jobs.values() for part in [job, *job["steps"]]):
        found.append("llvm.yml: stores an LLVM that two builds did not agree on")
    if any("stored-compiler.sh" not in "\n".join(text(step) for step in jobs[job_id]["steps"]) for job_id in ("tools", "build")):
        found.append("llvm.yml: builds with a compiler that llvm.txt does not name")
    if not any("CC=$PWD/build/cc CXX=$PWD/build/c++ TONIC_BUILD=$PWD/build tests/native-tools.sh --tools" in text(step) for step in jobs["tools"]["steps"]):
        found.append("llvm.yml: builds its tools with the runner's compiler")
    return found


def wiring_faults(documents):
    found = []
    for name, document in documents.items():
        for job_id, job in [("", document), *document["jobs"].items()]:
            granted = job.get("permissions", {} if job_id else None)
            if (name, job_id) == ("canary.yml", "publish") and granted == {"contents": "write"}:
                continue
            if not isinstance(granted, dict) or set(granted.values()) - {"read", "none"}:
                found.append(f"{name}: {job_id or 'the workflow'} may write to the repository")
    inputs = documents["stage2.yml"]["on"]["workflow_dispatch"]["inputs"]
    for name, value in inputs.items():
        if name.endswith("run-id") and value.get("required") is not True or \
                value.get("type") == "boolean" and value.get("default") is not False:
            found.append(f"stage2.yml: {name} is not required or not off by default")
    for name in ("stage2.yml", "build.yml", "hosts.yml", "test.yml"):
        if documents[name]["jobs"]["compare"].get("if") != "${{ !cancelled() }}":
            found.append(f"{name}: compare does not run after a failed test")
    for name in ("machine.yml", "host.yml"):
        if documents[name]["jobs"]["test"].get("if") != "${{ !cancelled() }}":
            found.append(f"{name}: test does not run after a failed build")
    sources = documents["sources.yml"]["jobs"]["sources"]
    call = documents["machine.yml"]["jobs"].get("sources", {})
    direct = [step.get("if") for step in documents["bootstrap.yml"]["jobs"]["bootstrap"]["steps"] if "tests/windows-compile.py" in text(step)]
    if (call.get("uses"), call.get("if")) != (LOCAL + "sources.yml", "${{ !cancelled() }}") or direct != ["${{ !cancelled() }}"] or \
            "if" in sources or sources.get("runs-on") != "${{ inputs.runner }}" or \
            not any("tests/windows-compile.py" in text(step) and "if" not in step for step in sources.get("steps", [])):
        found.append("sources.yml: may skip compiling the sources for Windows")
    for name, document in documents.items():
        for job_id, job in document["jobs"].items():
            steps = [text(step) for step in job.get("steps", []) if "if" not in step]
            configures = next((index for index, step in enumerate(steps) if "tests/windows-compile.py" in step), None)
            if configures is not None and not any("llvm_checkout" in step for step in steps[:configures]):
                found.append(f"{name}: {job_id} has no sources of LLVM")
            called = documents.get(str(job.get("uses", "")).rpartition("/")[2])
            if called is None:
                continue
            offered = (document["on"].get("workflow_dispatch") or {}).get("inputs") or {}
            declared = (called["on"]["workflow_call"] or {}).get("inputs") or {}
            asked = set(re.findall(r"inputs\.([\w-]+)", json.dumps(called["jobs"])))
            for shared in sorted(asked & set(offered) - set(declared)):
                found.append(f"{name}: its input {shared} reaches {job['uses'].rpartition('/')[2]}")
    for name, commands in COMPARED.items():
        compare = documents[name]["jobs"]["compare"]
        for index, wanted in enumerate(commands):
            step = next((step for step in compare["steps"] if wanted in text(step)), None)
            if not step or index > 1 and step.get("if") != "${{ !cancelled() }}":
                found.append(f"{name}: compare may skip {wanted}")
            elif wanted == "require-chains.sh" and step.get("env") != {
                    f"RESULT_{need.upper()}": f"${{{{ needs.{need}.result }}}}" for need in compare["needs"]}:
                found.append(f"{name}: compare does not check every result")
    for key, job in expand(documents, "stage2.yml", {}).items():
        host, kind = job["scope"].get("inputs.host"), key.rpartition("/")[2]
        if not host or kind not in ORDER:
            continue
        mac = host.endswith("-macos")
        if kind in PARTS and job["job"].get("timeout-minutes", 360) > 180:
            found.append(f"stage2.yml: {key} may run longer than 180 minutes")
        position = -1
        for wanted in ORDER[kind]:
            if isinstance(wanted, tuple):
                wanted = wanted[0 if mac else 1]
            wanted = wanted and wanted.replace("HOST", host)
            matches = [index for index, step in enumerate(job["steps"]) if wanted and wanted in text(step)]
            if not wanted:
                continue
            if not matches or matches[0] < position:
                found.append(f"stage2.yml: {key} does not run {wanted} in order")
                continue
            position = matches[0]
            condition = str(job["steps"][position].get("if", ""))
            if condition and not re.fullmatch(r"(\$\{\{ )?!?endsWith\(inputs\.host, '-macos'\)( \}\})?", condition):
                found.append(f"stage2.yml: {key} may skip {wanted}")
        if kind in PARTS:
            found += part_faults("stage2.yml", key, job, host, kind)
            options = next((step["with"] for step in job["steps"] if step.get("uses") == "./.github/actions/test-host"), {})
            for name, value in TESTED.items():
                if options.get(name) != value.replace("HOST", host):
                    found.append(f"stage2.yml: {key} passes {options.get(name)!r} as {name}")
            if not re.fullmatch(r"\$\{\{ endsWith.*/headers.*\}\}", str(options.get("headers", ""))):
                found.append(f"stage2.yml: {key} does not pass the Clang headers")
            if not any(step.get("if") == "always()" and step.get("with", {}).get("name") == PARTS[kind].replace("HOST", host)
                       for step in job["steps"]):
                found.append(f"stage2.yml: {key} may lose its results")
    return found


class Workflows(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.documents = {path.name: load(path) for path in sorted((GITHUB / "workflows").glob("*.yml"))}

    def reject(self, message, change):
        broken = copy.deepcopy(self.documents)
        change(broken, {name: document["jobs"] for name, document in broken.items()})
        self.assertIn(message, "\n".join(faults(broken)))

    def test_current(self):
        self.assertEqual(faults(self.documents), [])

    def test_current_actions(self):
        paths = sorted((GITHUB / "actions").glob("*/action.yml"))
        self.assertTrue(paths)
        self.assertEqual([fault for path in paths for fault in unpinned(path.parent.name, load(path))], [])
        steps = load(GITHUB / "actions/test-host/action.yml")["runs"]["steps"]
        self.assertEqual([step_name(step) for step in steps if "if" in step], ["Set Windows build environment for the update tools"])
        self.assertFalse([step_name(step) for step in steps if step.get("continue-on-error")])

    def test_order(self):
        self.reject("form a cycle", lambda _, jobs: jobs["stage2-host.yml"]["build"].update(needs="test"))
        self.reject("which no earlier job uploads", lambda _, jobs: jobs["stage2-host.yml"]["test"].update(needs="build"))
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

        def part(_, jobs):
            step = next(step for step in jobs["machine-build.yml"]["build"]["steps"] if step.get("name") == "Package")
            step["run"] = step["run"].replace("/out .", "/out tonic $(cat build/stage1/tonic-build/tool-names.txt) lib")
        self.reject("packages less than the whole output folder", part)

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
        self.reject("stage1.yml: tests", lambda _, jobs: jobs["build.yml"]["machine"]["strategy"]["matrix"]["include"].pop())
        self.reject("not only for build/machine[x86_64-linux]/build",
                    lambda _, jobs: jobs["build.yml"]["machine"].update(needs="scripts"))
        self.reject("stage1.yml: compare does not wait", lambda _, jobs: jobs["build.yml"]["compare"].update(needs="scripts"))
        self.reject("is not tested on windows-2025", lambda _, jobs:
                    jobs["build.yml"]["machine"]["strategy"]["matrix"]["include"][0].update({"cross-runner": "windows-11-arm"}))
        self.reject("not every host", lambda _, jobs: jobs["test.yml"]["test"]["strategy"]["matrix"]["include"].pop())

        def fault(index, **changes):
            return lambda _, jobs: jobs["faults.yml"]["host"]["strategy"]["matrix"]["include"][index].update(changes)
        self.reject("not every host puts its faults back", fault(3, runner="windows-2022"))
        self.reject("not every host puts its faults back", lambda _, jobs: jobs["faults.yml"]["host"]["strategy"]["matrix"]["include"].pop())
        self.reject("is not built as hosts.yml builds it", fault(3, target="aarch64-windows-gnu"))
        self.reject("is not built as hosts.yml builds it", fault(5, target=""))

        self.reject("not every host is built for its own target",
                    lambda _, jobs: jobs["hosts.yml"]["machine"]["strategy"]["matrix"]["include"][0].update(target="x86_64-linux-gnu"))
        self.reject("check.yml: tests", lambda _, jobs: jobs["hosts.yml"]["machine"]["strategy"]["matrix"]["include"].pop())
        for needs in ("scripts", ["machine"], ["faster"]):
            self.reject("check.yml: compare does not wait", lambda _, jobs: jobs["hosts.yml"]["compare"].update(needs=needs))
        for change in ({"if": "${{ success() }}"}, {"needs": ["scripts", "bootstrap"]}):
            self.reject("tests the faster hosts in another way", lambda _, jobs: jobs["hosts.yml"]["faster"].update(change))
        self.reject("tests the faster hosts in another way", lambda _, jobs: jobs["hosts.yml"]["faster"]["with"].update(link="whole"))
        self.reject("check.yml: tests", lambda _, jobs: jobs["hosts.yml"]["faster"]["strategy"]["matrix"]["include"].pop())

        def seed(_, jobs):
            for step in jobs["stage2-host.yml"]["build"]["steps"]:
                if step.get("uses") == "./.github/actions/seed":
                    step["with"]["host"] = "${{ inputs.host }}"
        self.reject("is built by", seed)

    def test_parts(self):
        workflow = (GITHUB / "workflows/test-host.yml").read_text()
        for host in BUILDERS:
            self.assertEqual(parts_in(workflow, host), list(WINDOWS_PARTS if host.endswith("-windows") else CHECKED_PARTS))

        def rows(jobs):
            return jobs["stage2-host.yml"]["test"]["strategy"]["matrix"]["include"]
        self.reject("compare does not wait", lambda _, jobs: rows(jobs).pop())
        self.reject("both upload", lambda _, jobs: rows(jobs)[1].update(results=rows(jobs)[0]["results"]))
        self.reject("as 'features' and uploads", lambda _, jobs: rows(jobs)[1].update(results="results-features-${{ inputs.host }}"))
        for lost in (', "real"', ', "pieces"', ', "builds"', ', "features"'):
            def lose(_, jobs):
                matrix = jobs["test-host.yml"]["test"]["strategy"]["matrix"]
                matrix["part"] = matrix["part"].replace(lost, "")
            self.reject(": tests [", lose)

        def upload(name):
            return lambda _, jobs: next(step for step in jobs["test-host.yml"]["test"]["steps"]
                                        if step.get("with", {}).get("name") == RESULTS)["with"].update(name=name)
        self.reject("both upload", upload("results-${{ inputs.host }}"))
        self.reject("as 'features' and uploads", upload("results-${{ matrix.part }}-${{ inputs.host }}"))
        for name in ("stage2-host.yml", "test-host.yml"):
            self.reject("runs 'all' as", lambda _, jobs: next(
                step for step in jobs[name]["test"]["steps"] if step.get("uses") == "./.github/actions/test-host")["with"].update(part="all"))

    def test_partial_runs(self):
        self.reject("test may leave out a host",
                    lambda _, jobs: jobs["machine.yml"]["test"]["with"].update(wanted=False))
        self.reject("compare may leave out a host",
                    lambda _, jobs: jobs["build.yml"]["compare"].update({"with": {"hosts": "x86_64-linux"}}))
        self.reject("test.yml: leaves out a host", lambda documents, _:
                    documents["test.yml"]["on"]["workflow_dispatch"]["inputs"]["hosts"].update(default="x86_64-linux"))

    def test_canary(self):
        document = self.documents["canary.yml"]
        self.assertEqual(document["on"], {"workflow_run": {"workflows": ["check"], "types": ["completed"], "branches": ["main"]}})
        jobs = document["jobs"]
        self.assertEqual(set(jobs), {"packages", "publish"})
        self.assertEqual(jobs["packages"]["if"], " && ".join([
            "github.event.workflow_run.conclusion == 'success'", "github.event.workflow_run.event == 'push'",
            "github.event.workflow_run.head_branch == 'main'", "github.event.workflow_run.head_repository.full_name == github.repository",
            "github.event.workflow_run.path == '.github/workflows/check.yml'"]))
        self.assertEqual(jobs["publish"]["needs"], "packages")
        self.assertEqual(jobs["publish"]["if"], "needs.packages.outputs.ready == 'true'")
        self.assertEqual(jobs["publish"]["permissions"], {"contents": "write"})
        for job in jobs.values():
            self.assertEqual(job["steps"][0]["with"]["ref"], "${{ github.event.workflow_run.head_sha }}")
            self.assertFalse(any("${{" in step.get("run", "") for step in job["steps"]))
        self.reject("packages may publish", lambda _, jobs: jobs["canary.yml"]["packages"]["steps"].append({"run": "gh release upload v1"}))
        self.reject("publish may write", lambda _, jobs: jobs["canary.yml"]["publish"]["permissions"].update(actions="write"))
        broken = copy.deepcopy(self.documents)
        for name, workflow in broken.items():
            for key, part in [("", workflow), *workflow["jobs"].items()]:
                if (name, key) == ("canary.yml", "publish"):
                    continue
                before = dict(part)
                part["permissions"] = {"contents": "write"}
                self.assertIn(f"{name}: {key or 'the workflow'} may write to the repository", wiring_faults(broken))
                part.clear()
                part.update(before)

    def test_release(self):
        self.reject("release.yml: does not require", lambda _, jobs: jobs["release.yml"]["verify"]["steps"].pop(2))
        self.reject("without the checks", lambda _, jobs: jobs["release.yml"]["publish"].pop("needs"))
        self.reject("without the checks", lambda _, jobs: jobs["release.yml"]["publish"].update({"if": "always()"}))
        self.reject("without the checks", lambda _, jobs: jobs["release.yml"]["publish"].pop("environment"))
        self.reject("publishes by default", lambda documents, _:
                    documents["release.yml"]["on"]["workflow_dispatch"]["inputs"]["publish"].update(default=True))
        self.reject("release.yml: publish may write", lambda _, jobs:
                    jobs["release.yml"]["publish"].update(permissions={"contents": "write"}))
        self.reject("stage2.yml: compare may publish", lambda _, jobs:
                    jobs["stage2.yml"]["compare"]["steps"].append({"run": "gh release create v1"}))
        for index, step in enumerate(self.documents["release.yml"]["jobs"]["publish"]["steps"]):
            if "run" in step:
                self.reject("before the owner has approved", lambda _, jobs: jobs["release.yml"]["publish"]["steps"].pop(index))
                self.reject("before the owner has approved",
                            lambda _, jobs: jobs["release.yml"]["publish"]["steps"][index].update({"if": "always()"}))
        self.reject("before the owner has approved", lambda _, jobs: jobs["release.yml"]["publish"]["steps"].reverse())

    def test_training(self):
        for wanted in ("verify-run", "llvm-tools.sh"):
            def drop(_, jobs):
                steps = jobs["profile.yml"]["build"]["steps"]
                steps[:] = [step for step in steps if wanted not in text(step)]
            self.reject("trains without checking", drop)

    def test_windows_sources(self):
        message = "may skip compiling the sources for Windows"
        self.reject(message, lambda _, jobs: jobs["machine.yml"].pop("sources"))
        self.reject(message, lambda _, jobs: jobs["machine.yml"]["sources"].pop("if"))
        self.reject(message, lambda _, jobs: jobs["sources.yml"]["sources"]["steps"].pop())
        self.reject(message, lambda _, jobs: jobs["sources.yml"]["sources"]["steps"][-1].update({"if": "success()"}))
        self.reject("sources has no sources of LLVM", lambda _, jobs: jobs["sources.yml"]["sources"]["steps"].pop(-2))

    def test_inputs_of_a_caller(self):
        def name_it_alike(documents, _):
            documents["build.yml"]["on"]["workflow_call"]["inputs"].pop("llvm")
        self.reject("stage1.yml: its input llvm reaches build.yml", name_it_alike)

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
                steps = jobs["machine-build.yml"]["build"]["steps"]
                action(steps, next(step for step in steps if step.get("with", {}).get("name") == "tonic-${{ inputs.cross }}"))
            return change
        self.reject("drops the upload of tonic-${{ inputs.cross }}", edit(lambda _, upload: upload.pop("if")))
        self.reject("reads cross, which is no earlier step",
                    edit(lambda steps, _: next(step for step in steps if step.get("id") == "cross").pop("id")))

    def test_wiring(self):
        def edit(job, wanted, change):
            def apply(_, jobs):
                steps = jobs["stage2-host.yml"][job]["steps"]
                change(steps, next(index for index, step in enumerate(steps) if wanted in text(step)))
            return apply

        def option(name, value):
            return edit("test", "actions/test-host", lambda steps, index: steps[index]["with"].update({name: value}))
        for job, wanted in (("build", "verify-run"), ("build", "verify-reference.sh"), ("build", "profiles/"),
                            ("build", "llvm-tools.sh"), ("build", "write-raw"),
                            ("package", "package.sh"), ("test", "verify-reference.sh"), ("test", "verify-release.sh")):
            with self.subTest(wanted):
                self.reject("does not run", edit(job, wanted, lambda steps, index: steps.pop(index)))
                self.reject("may skip", edit(job, wanted, lambda steps, index: steps[index].update({"if": "inputs.practice"})))
        self.reject("does not run verify-release.sh in order",
                    edit("test", "verify-release.sh", lambda steps, index: steps.insert(0, steps.pop(index))))
        self.reject("as tonic", option("tonic", "${{ steps.verify.outputs.tonic }}"))
        self.reject("as bar-strict-update", option("bar-strict-update", "false"))
        self.reject("as windows-clang-run-id", option("windows-clang-run-id", ""))
        self.reject("Clang headers", option("headers", ""))
        self.reject("lose its results", edit("test", "${{ matrix.results }}", lambda steps, index: steps[index].pop("if")))
        for name, commands in COMPARED.items():
            for wanted in commands:
                def drop(_, jobs):
                    steps = jobs[name]["compare"]["steps"]
                    steps[:] = [step for step in steps if wanted not in text(step)]
                self.reject(f"{name}: compare may skip {wanted}", drop)
        for name in ("stage2.yml", "build.yml", "hosts.yml", "test.yml"):
            self.reject(f"{name}: compare does not run after a failed test", lambda _, jobs: jobs[name]["compare"].pop("if"))
        for name in ("machine.yml", "host.yml"):
            self.reject(f"{name}: test does not run after a failed build", lambda _, jobs: jobs[name]["test"].pop("if"))
            self.reject("does not test this run", lambda _, jobs: jobs[name]["test"]["with"].pop("run-id"))
        self.reject("check every result",
                    lambda _, jobs: jobs["stage2.yml"]["compare"]["steps"][-1]["env"].pop("RESULT_HOST"))
        self.reject("longer than 180", lambda _, jobs: jobs["stage2-host.yml"]["test"].pop("timeout-minutes"))
        self.reject("may write", lambda documents, _: documents["stage2.yml"].update(permissions={"contents": "write"}))
        self.reject("may write", lambda documents, _: documents["stage2.yml"].pop("permissions"))

        def optional(documents, _):
            documents["stage2.yml"]["on"]["workflow_dispatch"]["inputs"]["clang-run-id"]["required"] = False
        self.reject("clang-run-id is not required", optional)

    def test_long_runs(self):
        self.reject("not one at a time", lambda documents, _: documents["check.yml"]["concurrency"].update(group="check-${{ github.sha }}"))
        self.reject("not one at a time", lambda documents, _: documents["check.yml"]["concurrency"].update({"cancel-in-progress": True}))
        message = "main's long run may leave something out"
        self.reject(message, lambda _, jobs: jobs["check.yml"]["build"].update({"if": "github.event_name != 'push'"}))
        self.reject(message, lambda _, jobs: jobs["check.yml"]["pieces"].update({"if": "github.event_name != 'push'"}))
        self.reject(message, lambda _, jobs: jobs["check.yml"].update(earlier={"steps": []}))
        message = "may link what another run linked"
        for link in ("keep", "reuse"):
            self.reject(f"check.yml: build {message}", lambda _, jobs: jobs["check.yml"]["build"]["with"].update(link=link))
        self.reject(f"landing-machine.yml: build {message}", lambda _, jobs: jobs["landing-machine.yml"]["build"]["with"].update(link="keep"))

    def test_the_macs_run_the_rest_after_main(self):
        message = "does not follow each green long run of main"
        self.reject(message, lambda documents, _: documents["macs.yml"]["on"]["workflow_run"].update(workflows=["landing"]))
        self.reject(message, lambda documents, _: documents["macs.yml"]["concurrency"].update(group="macs"))
        self.reject(message, lambda documents, _: documents["macs.yml"].update({"run-name": "macs"}))
        message = "may test compilers that main's long run did not pass"
        self.reject(message, lambda _, jobs: jobs["macs.yml"]["tested"].pop("if"))
        self.reject(message, lambda _, jobs: jobs["macs.yml"]["tested"]["steps"][-1].update(run="echo commit=main"))
        self.reject(message, lambda _, jobs: jobs["macs.yml"]["tested"]["steps"][-1].update({"continue-on-error": True}))
        message = "macs.yml: leaves out a test"
        for job in MACS:
            self.reject(message, lambda _, jobs: jobs["macs.yml"].pop(job))
        self.reject(message, lambda _, jobs: jobs["macs.yml"]["x86_64"]["with"].update(scope="own"))
        self.reject(message, lambda _, jobs: jobs["macs.yml"]["x86_64"]["with"].pop("run-id"))
        self.reject(message, lambda _, jobs: jobs["macs.yml"]["compare"]["with"].update(own="x86_64-macos"))
        self.reject("test may test less", lambda _, jobs: jobs["machine.yml"]["test"]["with"].update(scope="own"))
        self.reject("test may test less", lambda _, jobs: jobs["host.yml"]["test"]["with"].update(scope="own"))
        self.reject("compare may test less", lambda _, jobs: jobs["hosts.yml"]["compare"]["with"].update(own="x86_64-linux"))
        self.reject("test may test less, or another commit", lambda _, jobs: jobs["host.yml"]["test"]["with"].update(commit="main"))
        self.reject("compare takes results of another run", lambda _, jobs: jobs["hosts.yml"]["compare"]["with"].update({"run-id": "1"}))
        self.reject("a run tests less by default", lambda documents, _:
                    documents["test-host.yml"]["on"]["workflow_call"]["inputs"]["scope"].update(default="own"))
        for name, job in (("test-host.yml", "test"), ("compare.yml", "compare"), ("changed-inputs.yml", "changed")):
            self.reject(f"{name}: does not test the commit it was given",
                        lambda _, jobs: jobs[name][job]["steps"][0]["with"].update(ref="${{ github.sha }}"))
        self.reject("does not take the other hosts' results", lambda _, jobs: jobs["compare.yml"]["compare"]["steps"].__setitem__(
            slice(None), [step for step in jobs["compare.yml"]["compare"]["steps"] if "TESTED_RUN" not in text(step)]))
        self.reject("may miss a part of a Windows host", lambda _, jobs: next(
            step for step in jobs["compare.yml"]["compare"]["steps"] if "WINDOWS_PARTS" in step.get("env", {}))["env"].update(WINDOWS_PARTS="real"))
        self.reject("does not compare what it was given", lambda _, jobs: jobs["compare.yml"]["compare"]["env"].pop("OWN_TARGETS"))

    def test_stored(self):
        message = "host-build.yml: builds with a compiler or an LLVM that llvm.txt does not name"
        self.reject(message, lambda _, jobs: jobs["host-build.yml"]["build"]["steps"].insert(3, {"run": ".github/scripts/prebuilt.sh llvm-aarch64-linux build/stage1/llvm"}))
        self.reject(message, lambda _, jobs: jobs["host-build.yml"]["build"]["steps"].insert(3, {"run": "./bootstrap"}))
        self.reject(message, lambda _, jobs: jobs["host-build.yml"]["build"]["steps"].pop(2))
        message = "host-build.yml: may link what another run linked"
        self.reject(message, lambda _, jobs: jobs["host-build.yml"]["build"]["steps"].insert(3, {"uses": "actions/cache/restore@" + "0" * 40}))
        self.reject(message, lambda _, jobs: jobs["host-build.yml"]["build"]["env"].update(TONIC_LTO_CACHE="${{ env.LTO }}"))
        self.reject("llvm.yml: builds its tools with the runner's compiler", lambda _, jobs: next(
            step for step in jobs["llvm.yml"]["tools"]["steps"] if "CC=$PWD" in step.get("run", "")).update(run="tests/native-tools.sh --tools"))
        for name in ("host.yml", "landing-machine.yml"):
            message = f"{name}: a compiler that ships misses the native tests"
            self.reject(message, lambda _, jobs: jobs[name].pop("native"))
            self.reject(message, lambda _, jobs: jobs[name]["native"]["with"].update(host="x86_64-linux"))
        for index in (2, 3, 4):
            self.reject("native.yml: does not run", lambda _, jobs: jobs["native.yml"]["test"]["steps"].pop(index))
        message = "llvm.yml: stores an LLVM that two builds did not agree on"
        self.reject(message, lambda _, jobs: jobs["llvm.yml"]["build"]["strategy"]["matrix"].update(copy=["first"]))
        self.reject(message, lambda _, jobs: jobs["llvm.yml"]["build"]["strategy"]["matrix"]["host"].pop())
        self.reject(message, lambda _, jobs: jobs["llvm.yml"]["compare"]["steps"][-1].update(run="true"))
        self.reject(message, lambda _, jobs: jobs["llvm.yml"]["compare"]["steps"][-1].update({"continue-on-error": True}))
        for job in ("tools", "build"):
            self.reject("llvm.yml: builds with a compiler", lambda _, jobs: jobs["llvm.yml"][job]["steps"].__setitem__(
                slice(None), [step for step in jobs["llvm.yml"][job]["steps"] if "stored-compiler.sh" not in text(step)]))

    def test_what_a_full_run_may_leave_out(self):
        for change in ({"commit": "main"}, {"host": "x86_64-linux"}):
            self.reject("pieces.yml: leaves out the changed inputs", lambda _, jobs: jobs["pieces.yml"]["pieces"]["with"].update(change))
        for job in ("windows-pieces", "whole"):
            self.reject("long run leaves out a test", lambda _, jobs: jobs["host.yml"].pop(job))
        self.reject("long run leaves out a test", lambda _, jobs: jobs["host.yml"]["whole"].pop("if"))
        for option in ("host", "target"):
            self.reject("long run leaves out a test", lambda _, jobs: jobs["host.yml"]["whole"]["with"].update({option: "x86_64-linux"}))
        self.reject("a full run may leave out whole", lambda _, jobs: jobs["host.yml"]["whole"].update({"if": "false"}))
        self.reject("whole may link what another run linked", lambda _, jobs: jobs["host.yml"]["whole"]["with"].update(link="reuse"))
        for step in ("Fetch the tonic that this run tests", "Compare it with the tonic that this run tests"):
            self.reject("main may test another tonic than one linked from nothing", lambda _, jobs: next(
                found for found in jobs["host-build.yml"]["build"]["steps"] if found.get("name") == step).update(run="true"))
        self.reject("long run leaves out a test", lambda _, jobs: jobs["check.yml"]["build"].update(uses=LOCAL + "build.yml"))
        self.reject("test waits for a job that a full run skips", lambda _, jobs: jobs["host.yml"]["test"].update(needs=["build", "windows-pieces"]))
        for name, job in (("pieces.yml", "compiler"), ("host.yml", "pins")):
            self.reject(f"{name}: leaves out {job}", lambda _, jobs: jobs[name].pop(job))
            self.reject(f"{name}: leaves out {job}", lambda _, jobs: jobs[name][job]["steps"].pop())
        self.reject("a full run may leave out pins", lambda _, jobs: jobs["host.yml"]["pins"].update({"if": "false"}))
        self.reject("a full run may leave out compiler", lambda _, jobs: jobs["pieces.yml"]["compiler"].update({"if": "github.event_name != 'push'"}))
        self.reject("test waits for a job that a full run skips", lambda _, jobs: jobs["host.yml"]["test"].update(needs=["build", "native"]))
        self.reject("a full run may leave out native", lambda _, jobs: jobs["host.yml"]["native"].update({"if": "false"}))
        self.reject("a full run may leave out windows-pieces", lambda _, jobs: jobs["host.yml"]["windows-pieces"].update({"if": "false"}))
        self.reject("may start no long run", lambda documents, _: documents["check.yml"]["on"]["push"].update({"paths-ignore": ["src/**"]}))
        self.reject("compiler has two steps named 'Tools'",
                    lambda _, jobs: jobs["pieces.yml"]["compiler"]["steps"].insert(0, {"name": "Tools", "run": "true", "if": False}))
        broken = copy.deepcopy(self.documents)
        seen = {(name, job_id): job for entry in ("check.yml", "stage1.yml") for name, job_id, job in reached(broken, entry)}
        for (name, job_id), job in seen.items():
            for part in [job, *job.get("steps", [])]:
                changes = [("continue-on-error", True, f"{name}: {job_id} stays green")]
                if part is not job:
                    changes.append(("if", False, f"{name}: {step_name(part)!r} runs if False"))
                for key, value, message in changes:
                    before = dict(part)
                    part[key] = value
                    self.assertIn(message, "\n".join(full_run_faults(broken)))
                    part.clear()
                    part.update(before)
        self.assertEqual(full_run_faults(broken), [])

    def test_landings(self):
        for job in ("scripts", "bootstrap", "machine"):
            self.reject(f"{job} does not follow the plan", lambda _, jobs: jobs["landing.yml"][job].update({"if": "false"}))
        self.reject("machine may leave out a host", lambda _, jobs: jobs["landing.yml"]["machine"]["with"].update(leave="x86_64-macos"))
        self.reject("starts on a red main", lambda _, jobs: jobs["landing.yml"]["plan"]["steps"].pop(1))
        message = "may land without every result"
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["land"]["needs"].remove("machine"))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["land"].pop("if"))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["land"]["env"].update(RESULTS="success"))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["land"]["steps"].pop())
        for job in ("bootstrap", "machine"):
            self.reject("landing.yml: leaves out a host", lambda _, jobs: jobs["landing.yml"][job]["strategy"]["matrix"]["include"].pop())
        self.reject("test may be left out", lambda _, jobs: jobs["landing-machine.yml"]["test"].update({"if": "false"}))
        self.reject("does not test this run", lambda _, jobs: jobs["landing-host.yml"]["test"]["steps"].pop(1))
        self.reject("build may leave out a host", lambda _, jobs: jobs["check.yml"]["build"]["with"].update(leave="x86_64-macos"))
        message = "missing plan or repair input"
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["plan"]["env"].update(REPAIRS=""))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["plan"]["steps"][-1].update(run="true"))
        for name, job, steps in (("landing.yml", "plan", (1, -1)), ("landing.yml", "land", (-1,)), ("landing-host.yml", "test", (1, -2, -1)),
                                 ("host-build.yml", "build", (2, 3, 4, 6, 7, 8)), ("bootstrap.yml", "bootstrap", (2, 3, 4, 5))):
            for step in steps:
                self.reject("a landing leaves out steps", lambda _, jobs: jobs[name][job]["steps"][step].update({"if": "false"}))
                self.reject(f"{job} stays green after a failure", lambda _, jobs: jobs[name][job]["steps"][step].update({"continue-on-error": True}))
        for name, job in (("landing.yml", "scripts"), ("landing-machine.yml", "test"), ("landing-host.yml", "test"), ("host-build.yml", "build"), ("bootstrap.yml", "bootstrap")):
            self.reject(f"{job} stays green after a failure", lambda _, jobs: jobs[name][job].update({"continue-on-error": True}))
        message = "does not run what the plan names"
        self.reject(message, lambda _, jobs: jobs["landing-host.yml"]["test"]["strategy"]["matrix"].update(phases=["short"]))
        self.reject(message, lambda _, jobs: jobs["landing-machine.yml"]["test"]["with"].update(jobs='["short"]'))
        self.reject(message, lambda _, jobs: jobs["landing-host.yml"]["test"]["steps"][-1].update({"if": "false"}))

    def test_what_may_land(self):
        step = self.documents["landing.yml"]["jobs"]["land"]["steps"][-1]["run"].partition("python3")[0]
        cases = [("success success success success", 0), ("success success success", 1), ("", 1)]
        for index in range(4):
            for bad in ("failure", "cancelled", "skipped"):
                words = ["success"] * 4
                words[index] = bad
                cases.append((" ".join(words), 1))
        for results, status in cases:
            with self.subTest(results=results):
                self.assertEqual(subprocess.run(["bash", "-ec", step], env={"RESULTS": results},
                                                stdout=subprocess.DEVNULL).returncode, status)

    def test_sweeps(self):
        self.reject("every host may put its faults back outside main",
                    lambda _, jobs: jobs["faults.yml"]["host"]["with"].update(chosen="${{ inputs.host == 'all' }}"))
        self.reject("hosts may run outside main", lambda _, jobs: jobs["targets.yml"]["hosts"].pop("if"))
        self.reject("compare may run outside main", lambda _, jobs: jobs["targets.yml"]["compare"].update({"if": "${{ !cancelled() }}"}))
        for name in ("faults.yml", "targets.yml"):
            self.reject(f"{name}: leaves out what was asked for", lambda _, jobs: jobs[name]["only-main"].update({"if": "false"}))
            self.reject(f"{name}: leaves out what was asked for", lambda _, jobs: jobs[name]["only-main"]["steps"][-1].update(run="true"))

    def test_pins(self):
        def step(**changes):
            return lambda _, jobs: jobs["stage2-host.yml"]["test"]["steps"][0].update(changes)
        commit = "11d5960a326750d5838078e36cf38b85af677262"
        for uses in ("actions/checkout", "actions/checkout@v4", "actions/checkout@main", f"actions/checkout@{commit[:12]}", "docker://alpine:3.20"):
            self.reject(f"{uses} is not pinned to a commit", step(uses=uses))
        self.reject("is not pinned to a commit", lambda _, jobs: jobs["build.yml"]["scripts"].update(uses="a/b/.github/workflows/c.yml@v1"))
        self.assertEqual(unpinned("", {"steps": [{"uses": f"actions/checkout@{commit}"}, {"uses": "./.github/actions/seed"}]}), [])
        self.reject("does not check out the dispatched commit", step(**{"with": {}}))


if __name__ == "__main__":
    unittest.main()
