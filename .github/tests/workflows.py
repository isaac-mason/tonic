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
ENTRIES = (("stage1.yml", {}), ("stage2.yml", {"practice": False}), ("stage2.yml", {"practice": True}), ("check.yml", {}),
           ("landing.yml", {"run": "whole"}), ("landing.yml", {"run": "most"}), ("landing.yml", {"run": "short"}))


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
    ("machine-build.yml", "build", "Take the linked objects of the newest long run on main"): "${{ !cancelled() && inputs.link == 'reuse' && endsWith(inputs.cross, '-macos') }}",
    ("machine-build.yml", "build", "Cross-compile for ${{ inputs.cross }}"): "${{ !cancelled() && steps.bootstrap.outcome == 'success' }}",
    ("machine-build.yml", "build", "tonic-${{ inputs.cross }}"): "${{ !cancelled() && steps.cross.outcome == 'success' }}",
    ("machine-build.yml", "build", "Keep the linked objects for landings"): "${{ !cancelled() && inputs.link == 'keep' && endsWith(inputs.cross, '-macos') && steps.cross.outcome == 'success' }}",
    ("machine-build.yml", "build", "Keep the cross-built LLVM for later pushes"): "${{ !cancelled() && inputs.llvm == 'build' }}",
    ("machine-build.yml", "build", "llvm-cross-${{ inputs.cross }}"): "${{ !cancelled() && inputs.llvm == 'build' }}",
    ("test-host.yml", "test", "Test LLVM tool extraction on Windows"): "inputs.host == 'x86_64-windows' && matrix.part == 'test'",
    ("test-host.yml", "test", "Fetch the LLVM sources"): "matrix.part == 'test'",
    ("test-host.yml", "test", "Report"): "always() && steps.fetch.outcome == 'success'",
    ("test-host.yml", "test", "${{ matrix.results }}"): "always() && steps.fetch.outcome == 'success'",
    ("landing-host.yml", "test", "Fetch the LLVM sources"): "contains(matrix.phases, 'cache-programs') || contains(matrix.phases, 'upstream-driver')",
    ("sources.yml", "sources", "Fetch the LLVM that this run built"): "inputs.llvm == 'build'",
    ("sources.yml", "sources", "Unpack the prebuilt LLVM"): "inputs.llvm == 'prebuilt'",
    ("machine.yml", "windows-pieces", "Build pieces under another environment"): "${{ !cancelled() && steps.fetch.outcome == 'success' }}",
    ("machine.yml", "windows-pieces", "Change the files that sanitizer libraries link"): "${{ !cancelled() && steps.fetch.outcome == 'success' }}",
    ("pieces.yml", "pieces", "Check every pinned component"): "${{ !cancelled() && matrix.host == 'x86_64-linux' }}",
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
    value = re.sub(r"\$\{\{ *inputs\.practice && '([^']*)' \|\| '([^']*)' *\}\}",
                   lambda match: match[1 if str(scope.get("inputs.practice")) == "True" else 2], value)
    value = re.sub(r"\$\{\{ needs\.plan\.outputs\.run == 'most' && '([^']*)' \|\| '([^']*)' \}\}",
                   lambda match: match[1 if scope.get("inputs.run") == "most" else 2], value)
    if value == "${{ matrix.host != inputs.leave }}":
        return scope["matrix.host"] != scope.get("inputs.leave")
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
        only = re.search(r"needs\.plan\.outputs\.run ([!=]=) 'short'", str(job.get("if", "")))
        if only and (only[1] == "==") != (inputs.get("run") == "short"):
            instances[job_id] = before
            return before
        if "inputs.leave == inputs.cross" in str(job.get("if", "")) and inputs.get("leave", "") != inputs["cross"] or \
                job.get("if") == "inputs.wanted" and inputs.get("wanted", True) is False:
            instances[job_id] = before
            return before
        given = {f"inputs.{key}": value for key, value in inputs.items()}
        for row in resolve(job.get("strategy", {}).get("matrix", {}).get("include", [{}]), given):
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
    found = landing_faults(documents) + sweep_faults(documents) + full_run_faults(documents)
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
    crossed = {(row["cross"], row["host"], row["runner"], row["target"])
               for row in documents["build.yml"]["jobs"]["machine"]["strategy"]["matrix"]["include"]}
    if {(row["host"], row["builder"], row["build-runner"], row["target"]) for row in rows if row["target"]} != crossed:
        found.append("faults.yml: a cross-built host is not built as build.yml builds it")
    for name, document in documents.items():
        for job_id, job in document.get("jobs", {}).items():
            chooses = {"wanted", "hosts"} & set(job.get("with", {}))
            if chooses and (name, job_id) not in (("test.yml", "test"), ("test.yml", "compare"), ("machine.yml", "test"), ("build.yml", "compare")):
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
        if name != "stage2.yml":
            left = {"short": set(BUILDERS), "most": {"x86_64-macos"}}.get(inputs.get("run"), set())
            found += machine_faults(name, jobs, runners, {(host, part) for host in BUILDERS for part in ([None] if host in left else CHECKED_PARTS)})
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
    if job["job"].get("name") != part or options.get("part") != part or uploads != [CHECKED_PARTS.get(part, "").replace("HOST", host)]:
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
    if "if" in build or "needs" in build or (pieces.get("needs"), pieces.get("if")) != ("build", "${{ !cancelled() }}") or \
            set(check["jobs"]) != {"build", "pieces"}:
        found.append("check.yml: main's long run may leave something out")
    if build["with"].get("places") != f"${{{{ {push} && 1 || 3 }}}}" or \
            documents["build.yml"]["jobs"]["machine"]["with"].get("parts-at-once") != "${{ endsWith(matrix.host, '-macos') && inputs.places || 3 }}" or \
            documents["machine.yml"]["jobs"]["test"]["with"].get("at-once") != "${{ inputs.parts-at-once }}" or \
            documents["machine.yml"]["jobs"].get("sources", {}).get("needs") != ["build", "test"] or \
            documents["test-host.yml"]["jobs"]["test"]["strategy"].get("max-parallel") != "${{ inputs.at-once }}":
        found.append("check.yml: main's long run may take more than two Macs")
    for name, document in documents.items():
        for job_id, job in document["jobs"].items():
            link = job.get("with", {}).get("link")
            if "reuse" in str(link) and name not in ("landing-machine.yml", "landing.yml") or \
                    name != "landing.yml" and link not in (None, "reuse", "${{ inputs.link }}", f"${{{{ {push} && 'keep' || 'whole' }}}}"):
                found.append(f"{name}: {job_id} may link with the objects of an earlier run")
    jobs = landing["jobs"]
    for job_id, value in {"scripts": "== 'short'", "machine": "== 'short'", "whole": "!= 'short'", "pieces": "!= 'short'"}.items():
        if (jobs[job_id].get("needs"), jobs[job_id].get("if")) != ("plan", f"${{{{ needs.plan.outputs.run {value} }}}}"):
            found.append(f"landing.yml: {job_id} does not follow the plan")
    if jobs["whole"]["uses"] != build["uses"] or jobs["pieces"]["uses"] != pieces["uses"] or \
            {key: value for key, value in jobs["whole"]["with"].items() if key not in ("link", "leave")} != \
            {key: value for key, value in build["with"].items() if key not in ("link", "places")}:
        found.append("landing.yml: a whole landing runs less than main's long run")
    chosen = "needs.plan.outputs.run == 'most'"
    if jobs["whole"]["with"].get("leave") != f"${{{{ {chosen} && 'x86_64-macos' || '' }}}}" or \
            jobs["whole"]["with"].get("link") != f"${{{{ {chosen} && 'reuse' || 'whole' }}}}":
        found.append("landing.yml: a whole landing leaves out a host or links with old objects")
    if any("leave" in job.get("with", {}) and (name, job_id) not in (("landing.yml", "whole"), ("build.yml", "machine"))
           for name, document in documents.items() for job_id, job in document["jobs"].items()):
        found.append("a run that is no landing leaves out a host")
    machine, short = documents["machine.yml"]["jobs"], documents["machine.yml"]["jobs"].get("short", {})
    five = " ".join(row["host"] for row in documents["test.yml"]["jobs"]["test"]["strategy"]["matrix"]["include"] if row["host"] != "x86_64-macos")
    if machine["test"]["with"].get("wanted") != "${{ matrix.host != inputs.leave }}" or \
            (short.get("uses"), short.get("needs"), short.get("if")) != (
                LOCAL + "landing-host.yml", "build", "${{ !cancelled() && inputs.leave == inputs.cross }}") or \
            short["with"] != {"host": "${{ inputs.cross }}", "runner": "${{ inputs.cross-runner }}", "jobs": '["short"]'} or \
            sorted(re.findall(r"[\w]+-[a-z]+(?=[ '])", str(documents["build.yml"]["jobs"]["compare"].get("with", {}).get("hosts")))[1:]) != sorted(five.split()):
        found.append("machine.yml: a host that is left out has no short test, or compare misses another")
    gate = 'landing.py gate "$REPAIRS"'
    if 'landing.py plan origin/main "$GITHUB_OUTPUT" "$REPAIRS"' not in text(jobs["plan"]["steps"][-1]) or \
            any(jobs[job_id]["env"].get("REPAIRS") != "${{ inputs.repairs }}" for job_id in ("plan", "land")):
        found.append("landing.yml: a repair may run less than everything")
    if gate not in text(jobs["plan"]["steps"][1]) or "if" in jobs["plan"] or any("if" in step for step in jobs["plan"]["steps"]):
        found.append("landing.yml: starts on a red main")
    land = jobs["land"]
    wanted = " ".join(f"${{{{ needs.{job_id}.result }}}}" for job_id in jobs if job_id != "land")
    if land.get("needs") != [job_id for job_id in jobs if job_id != "land"] or land.get("if") != "${{ always() }}" or \
            land["env"].get("RESULTS") != wanted or land["env"].get("RUN") != "${{ needs.plan.outputs.run }}" or \
            gate not in text(land["steps"][-1]) or 'landing.py plan origin/main /dev/null "$REPAIRS"' not in text(land["steps"][-1]) or \
            land["steps"][0]["with"].get("fetch-depth") != 0 or "if" in land["steps"][-1]:
        found.append("landing.yml: may land without every result")
    if machines(documents, "landing.yml") != machines(documents, "build.yml"):
        found.append("landing.yml: leaves out a host")
    for name in ("landing-machine.yml", "landing-host.yml"):
        for job_id, job in documents[name]["jobs"].items():
            if job.get("if", "${{ !cancelled() }}") != "${{ !cancelled() }}" or job.get("continue-on-error"):
                found.append(f"{name}: {job_id} may be left out")
    host = documents["landing-host.yml"]["jobs"]["test"]
    options = next((step["with"] for step in host["steps"] if step.get("uses") == "./.github/actions/test-host" and "if" not in step), {})
    if host["strategy"]["matrix"] != {"phases": "${{ fromJSON(inputs.jobs) }}"} or options.get("phases") != "${{ matrix.phases }}" or \
            (options.get("host"), options.get("stage")) != ("${{ inputs.host }}", "stage1") or \
            jobs["machine"]["with"].get("jobs") != "${{ needs.plan.outputs.jobs }}" or \
            documents["landing-machine.yml"]["jobs"]["test"]["with"].get("jobs") != "${{ toJSON(fromJSON(inputs.jobs)[matrix.host]) }}":
        found.append("landing-host.yml: does not run what the plan names")
    return found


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
            if set([needs] if isinstance(needs, str) else needs) & set(SKIPPED):
                found.append(f"{name}: {job_id} waits for a job that a full run skips")
            for step in [job, *job.get("steps", [])]:
                if step.get("continue-on-error"):
                    found.append(f"{name}: {job_id} stays green after a failure")
            allowed = {("machine.yml", "short"): "${{ !cancelled() && inputs.leave == inputs.cross }}",
                       ("machine.yml", "windows-pieces"): "${{ !cancelled() && inputs.pieces && inputs.cross == 'x86_64-windows' }}",
                       ("test-host.yml", "test"): "inputs.wanted"}.get((name, job_id), "${{ !cancelled() }}")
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
    if documents["check.yml"]["jobs"]["build"]["with"].get("pieces") is not True or \
            documents["build.yml"]["jobs"]["machine"]["with"].get("pieces") != "${{ inputs.pieces }}":
        found.append("check.yml: main's long run leaves out the pieces on Windows")
    rows = documents["pieces.yml"]["jobs"]["pieces"]["strategy"]["matrix"]["include"]
    if [row["host"] for row in rows] != ["x86_64-linux", "aarch64-linux", "aarch64-macos"]:
        found.append("pieces.yml: leaves out a host")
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
    for name in ("stage2.yml", "build.yml", "test.yml"):
        if documents[name]["jobs"]["compare"].get("if") != "${{ !cancelled() }}":
            found.append(f"{name}: compare does not run after a failed test")
    if documents["machine.yml"]["jobs"]["test"].get("if") != "${{ !cancelled() }}":
        found.append("machine.yml: test does not run after a failed build")
    sources = documents["sources.yml"]["jobs"]["sources"]
    calls = [documents[name]["jobs"].get("sources", {}) for name in ("machine.yml", "landing-machine.yml")]
    if any((job.get("uses"), job.get("if")) != (LOCAL + "sources.yml", "${{ !cancelled() }}") for job in calls) or \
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
        self.reject("is not built as build.yml builds it", fault(3, builder="aarch64-linux"))
        self.reject("is not built as build.yml builds it", fault(5, target=""))

        def seed(_, jobs):
            for step in jobs["stage2-host.yml"]["build"]["steps"]:
                if step.get("uses") == "./.github/actions/seed":
                    step["with"]["host"] = "${{ inputs.host }}"
        self.reject("is built by", seed)

    def test_parts(self):
        self.assertEqual(parts_in((GITHUB / "workflows/test-host.yml").read_text()), list(CHECKED_PARTS))
        for name in ("stage2-host.yml", "test-host.yml"):
            def rows(jobs):
                return jobs[name]["test"]["strategy"]["matrix"]["include"]
            self.reject(": tests [" if name == "test-host.yml" else "compare does not wait", lambda _, jobs: rows(jobs).pop())
            self.reject("both upload", lambda _, jobs: rows(jobs)[1].update(results=rows(jobs)[0]["results"]))
            self.reject("as 'features' and uploads", lambda _, jobs: rows(jobs)[1].update(results="results-features-${{ inputs.host }}"))
            self.reject("runs 'all' as", lambda _, jobs: next(
                step for step in jobs[name]["test"]["steps"] if step.get("uses") == "./.github/actions/test-host")["with"].update(part="all"))

    def test_partial_runs(self):
        self.reject("a host that is left out has no short test",
                    lambda _, jobs: jobs["machine.yml"]["test"]["with"].update(wanted=False))
        self.reject("compare misses another",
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
        for name in ("stage2.yml", "build.yml", "test.yml"):
            self.reject(f"{name}: compare does not run after a failed test", lambda _, jobs: jobs[name]["compare"].pop("if"))
        self.reject("after a failed build", lambda _, jobs: jobs["machine.yml"]["test"].pop("if"))
        self.reject("check every result",
                    lambda _, jobs: jobs["stage2.yml"]["compare"]["steps"][-1]["env"].pop("RESULT_HOST"))
        self.reject("longer than 180", lambda _, jobs: jobs["stage2-host.yml"]["test"].pop("timeout-minutes"))
        self.reject("does not test this run", lambda _, jobs: jobs["machine.yml"]["test"]["with"].pop("run-id"))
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
        self.reject(message, lambda _, jobs: jobs["check.yml"]["pieces"].pop("if"))
        self.reject(message, lambda _, jobs: jobs["check.yml"].update(earlier={"steps": []}))
        message = "main's long run may take more than two Macs"
        self.reject(message, lambda _, jobs: jobs["check.yml"]["build"]["with"].pop("places"))
        self.reject(message, lambda _, jobs: jobs["build.yml"]["machine"]["with"].pop("parts-at-once"))
        self.reject(message, lambda _, jobs: jobs["machine.yml"]["test"]["with"].pop("at-once"))
        self.reject(message, lambda _, jobs: jobs["machine.yml"]["sources"].update(needs="build"))
        self.reject(message, lambda _, jobs: jobs["test-host.yml"]["test"]["strategy"].pop("max-parallel"))
        message = "may link with the objects of an earlier run"
        self.reject(f"check.yml: build {message}", lambda _, jobs: jobs["check.yml"]["build"]["with"].update(link="reuse"))
        self.reject(f"stage1.yml: build {message}", lambda _, jobs: jobs["stage1.yml"]["build"]["with"].update(link="reuse"))

    def test_what_a_full_run_may_leave_out(self):
        for host in range(3):
            self.reject("pieces.yml: leaves out a host", lambda _, jobs: jobs["pieces.yml"]["pieces"]["strategy"]["matrix"]["include"].pop(host))
        self.reject("leaves out the pieces on Windows", lambda _, jobs: jobs["build.yml"]["machine"]["with"].pop("pieces"))
        self.reject("sources waits for a job that a full run skips", lambda _, jobs: jobs["machine.yml"]["sources"].update(needs=["build", "short"]))
        self.reject("a full run may leave out compiler", lambda _, jobs: jobs["pieces.yml"]["compiler"].update({"if": "github.event_name != 'push'"}))
        self.reject("a full run may leave out windows-pieces", lambda _, jobs: jobs["machine.yml"]["windows-pieces"].update({"if": "false"}))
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
        self.reject("scripts does not follow the plan", lambda _, jobs: jobs["landing.yml"]["scripts"].pop("if"))
        self.reject("whole does not follow the plan", lambda _, jobs: jobs["landing.yml"]["whole"].update({"if": "false"}))
        message = "a whole landing runs less"
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["whole"]["with"].pop("pieces"))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["pieces"].update(uses=LOCAL + "sources.yml"))
        self.reject("starts on a red main", lambda _, jobs: jobs["landing.yml"]["plan"]["steps"].pop(1))
        message = "may land without every result"
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["land"]["needs"].remove("machine"))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["land"].pop("if"))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["land"]["env"].update(RESULTS="success"))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["land"]["steps"].pop())
        self.reject("leaves out a host", lambda _, jobs: jobs["landing.yml"]["machine"]["strategy"]["matrix"]["include"].pop())
        self.reject("test may be left out", lambda _, jobs: jobs["landing-machine.yml"]["test"].update({"if": "false"}))
        self.reject("does not test this run", lambda _, jobs: jobs["landing-host.yml"]["test"]["steps"].pop(1))
        message = "a whole landing leaves out a host or links with old objects"
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["whole"]["with"].update(link="reuse"))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["whole"]["with"].update(leave="x86_64-macos"))
        self.reject("no landing leaves out a host", lambda _, jobs: jobs["check.yml"]["build"]["with"].update(leave="x86_64-macos"))
        self.reject("has no short test", lambda _, jobs: jobs["machine.yml"].pop("short"))
        message = "a repair may run less than everything"
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["plan"]["env"].update(REPAIRS=""))
        self.reject(message, lambda _, jobs: jobs["landing.yml"]["plan"]["steps"][-1].update(run='landing.py plan origin/main "$GITHUB_OUTPUT" ""'))
        message = "does not run what the plan names"
        self.reject(message, lambda _, jobs: jobs["landing-host.yml"]["test"]["strategy"]["matrix"].update(phases=["short"]))
        self.reject(message, lambda _, jobs: jobs["landing-machine.yml"]["test"]["with"].update(jobs='["short"]'))
        self.reject(message, lambda _, jobs: jobs["landing-host.yml"]["test"]["steps"][-1].update({"if": "false"}))

    def test_what_may_land(self):
        step = self.documents["landing.yml"]["jobs"]["land"]["steps"][-1]["run"].partition("python3")[0]
        short, whole = "success success success skipped skipped", "success skipped skipped success success"
        cases = [("short", short, 0), ("most", whole, 0), ("whole", whole, 0), ("short", whole, 1), ("most", short, 1), ("whole", short, 1),
                 ("", short, 1), ("", "failure skipped skipped skipped skipped", 1)]
        for value, results in (("short", short), ("most", whole), ("whole", whole)):
            for index in range(5):
                for bad in ("failure", "cancelled", "skipped" if results.split()[index] == "success" else "success"):
                    words = results.split()
                    words[index] = bad
                    cases.append((value, " ".join(words), 1))
        for value, results, status in cases:
            with self.subTest(run=value, results=results):
                self.assertEqual(subprocess.run(["bash", "-ec", step], env={"RUN": value, "RESULTS": results},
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
