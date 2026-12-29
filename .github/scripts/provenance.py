#!/usr/bin/env python3
import argparse
import fnmatch
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

import attempts
import stage1_inputs

ROOT = Path(__file__).resolve().parents[2]
STAGE1 = ".github/workflows/stage1.yml"
STAGE2 = ".github/workflows/stage2.yml"
CHECK = ".github/workflows/check.yml"
MACS = ".github/workflows/macs.yml"
COMMIT = re.compile("[0-9a-f]{40}")
SHA256 = re.compile("[0-9a-f]{64}")
ARTIFACT = re.compile("sha256:[0-9a-f]{64}")
NUMBER = "(?:0|[1-9][0-9]*)"
IDENTIFIER = f"(?:{NUMBER}|[0-9]*[A-Za-z-][0-9A-Za-z-]*)"
VERSION = re.compile(f"{NUMBER}[.]{NUMBER}[.]{NUMBER}(?P<prerelease>-{IDENTIFIER}(?:[.]{IDENTIFIER})*)?")
BUILT_LLVM = {
    "tonic-aarch64-macos": "llvm-aarch64-macos",
    "tonic-x86_64-macos": "llvm-cross-x86_64-macos",
    "tonic-aarch64-linux": "llvm-aarch64-linux",
    "tonic-x86_64-linux": "llvm-x86_64-linux",
    "tonic-aarch64-windows": "llvm-cross-aarch64-windows",
    "tonic-x86_64-windows": "llvm-cross-x86_64-windows",
}
BUILDERS = {
    "aarch64-macos": ("aarch64-macos", "aarch64-macos"),
    "x86_64-macos": ("aarch64-macos", "x86_64-macos"),
    "aarch64-linux": ("aarch64-linux", "aarch64-linux-musl"),
    "x86_64-linux": ("x86_64-linux", "x86_64-linux-musl"),
    "aarch64-windows": ("aarch64-windows", "aarch64-windows-gnu"),
    "x86_64-windows": ("x86_64-windows", "x86_64-windows-gnu"),
}
PARTS = ("test", "features")
TEST_HOST = ".github/workflows/test-host.yml"
# host.yml skips these where they do not apply. .github/tests/workflows.py fails if it may skip any other.
SKIPPED = ("windows-pieces", "x86_64-macos / native", "x86_64-windows / native", "aarch64-windows / native",
           "x86_64-windows / whole", "aarch64-windows / whole", "aarch64-linux / pins", "x86_64-macos / pins",
           "aarch64-macos / pins", "x86_64-windows / pins", "aarch64-windows / pins")


def require(condition, message):
    if not condition:
        raise SystemExit(f"provenance: {message}")


def digest(path):
    with open(path, "rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest() if hasattr(hashlib, "file_digest") else \
            hashlib.sha256(source.read()).hexdigest()


def read_object(path):
    try:
        data = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise SystemExit(f"provenance: invalid {path}: {error}")
    require(isinstance(data, dict), f"{path} is not an object")
    return data


def write_object(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def this_run(practice):
    run, attempt, sha = (os.environ.get(name, "") for name in ("GITHUB_RUN_ID", "GITHUB_RUN_ATTEMPT", "GITHUB_SHA"))
    require(run.isdigit() and attempt.isdigit(), "GITHUB_RUN_ID and GITHUB_RUN_ATTEMPT must be numeric")
    require(COMMIT.fullmatch(sha), "GITHUB_SHA is not a commit")
    data = {"id": int(run), "path": STAGE2, "head_sha": sha, "attempt": int(attempt)}
    return dict(data, practice=True) if practice else data


def release_version(text):
    return None if "-practice" in text else VERSION.fullmatch(text)


def print_version(args):
    version = (ROOT / "version").read_text(encoding="utf-8").removesuffix("\n")
    require(release_version(version), f"{version!r} is not a version to release")
    print(version, end="")


def require_kind(practice, data, *names):
    for name in names:
        require(("-practice" in Path(name).name) == practice, f"{name} is {'not ' if practice else ''}a practice build")
    require(data.get("practice", False) is practice, f"this is {'not ' if practice else ''}a practice build")


def expected_run(practice, data):
    run, attempt = this_run(practice), data.get("attempt")
    require(type(attempt) is int and 1 <= attempt <= run["attempt"],
            f"manifest attempt is {attempt!r}, expected 1 to {run['attempt']}")
    return dict(run, attempt=attempt)


def expect(data, expected, extra):
    require(set(data) == set(expected) | extra, f"manifest fields are {sorted(data)}")
    for key, value in expected.items():
        require(type(data[key]) is type(value) and data[key] == value,
                f"manifest {key} is {data[key]!r}, expected {value!r}")


def api(path, paginate=False):
    command = ["gh", "api", *(["--paginate"] if paginate else []), path]
    text = subprocess.run(command, check=True, stdout=subprocess.PIPE, encoding="utf-8").stdout
    decoder = json.JSONDecoder()
    pages, index = [], 0
    while text[index:].strip():
        index += len(text[index:]) - len(text[index:].lstrip())
        page, index = decoder.raw_decode(text, index)
        pages.append(page)
    return pages if paginate else pages[0]


def git(*arguments):
    return subprocess.run(["git", *arguments], cwd=ROOT, check=True, stdout=subprocess.PIPE, encoding="utf-8").stdout


def fetch(commit):
    present = subprocess.run(["git", "cat-file", "-e", commit + "^{commit}"], cwd=ROOT, stderr=subprocess.DEVNULL)
    if present.returncode:
        git("fetch", "-q", "--depth", "1", "origin", commit)


def seed_inputs(seed, current, practice):
    fetch(seed)
    before, after = stage1_inputs.inputs(seed), stage1_inputs.inputs(current)
    for path in sorted(before.keys() | after.keys()):
        if before.get(path) != after.get(path):
            print(f"stage 1 input differs: {path}", file=sys.stderr)
    require(practice or stage1_inputs.digest(seed) == stage1_inputs.digest(current),
            f"stage 1 inputs of {seed} are not those of {current}")
    return stage1_inputs.digest(seed), before.get("pins") == after.get("pins")


def warn(title, message):
    print(f"::warning title={title}::{message}")
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write(f"> [!WARNING]\n> **{title}.** {message}\n\n")


def warn_of_another_commit(seed):
    current = os.environ["GITHUB_SHA"]
    if seed["inputs"] == stage1_inputs.digest(current):
        return
    title = "lib comes from another commit"
    message = f"This practice build takes lib from stage 1 at {seed['head_sha']} and tonic from {current}, and their " \
              "stage 1 inputs differ. A failed test may come from that mix and is not proof of a fault in tonic."
    warn(title, message)


def warn_of_old_profiles(commit):
    fetch(commit)
    pinned = re.search("^llvm_commit=(.*)$", git("show", f"{commit}:pins"), re.MULTILINE)[1]
    for _, target in sorted(BUILDERS.values()):
        fields = dict(line.split(None, 1) for line in git("show", f"{commit}:profiles/{target}.txt").splitlines())
        fetch(fields["source"])
        changed = git("diff", "--name-only", fields["source"], commit, "--", "src").splitlines()
        if changed:
            warn("The profile is older than src", f"{len(changed)} files of src changed after {target} was trained.")
        if fields["llvm"] != pinned:
            warn("The profile is of another LLVM", f"{target} was trained on {fields['llvm']}, and pins names {pinned}.")


def newest_artifacts(run):
    newest = {}
    path = f"repos/{os.environ['GITHUB_REPOSITORY']}/actions/runs/{run}/artifacts?per_page=100"
    for entry in sorted((entry for page in api(path, paginate=True) for entry in page["artifacts"]), key=lambda entry: entry["id"]):
        newest[entry["name"]] = entry
    return newest


def usable_digest(run, artifacts, name):
    require(name in artifacts, f"run {run} has no artifact {name}")
    require(not artifacts[name].get("expired"), f"artifact {name} of run {run} is expired")
    value = artifacts[name].get("digest")
    require(isinstance(value, str) and ARTIFACT.fullmatch(value), f"artifact {name} of run {run} has no digest")
    return value


def fetch_artifacts(args):
    require(args.run.isdigit(), f"input run id {args.run!r} is not numeric")
    artifacts, single = newest_artifacts(args.run), not any(letter in args.name for letter in "*?[")
    name = args.name
    if single and args.practice and name not in artifacts and f"practice-{name}" in artifacts:
        name = f"practice-{name}"
    names = [name] if single else sorted(fnmatch.filter(artifacts, name))
    require(names, f"run {args.run} has no artifact {args.name}")
    for name in names:
        expected = usable_digest(args.run, artifacts, name)
        with tempfile.TemporaryDirectory() as scratch:
            packed = Path(scratch) / "artifact.zip"
            with packed.open("wb") as output:
                subprocess.run(["gh", "api", f"repos/{os.environ['GITHUB_REPOSITORY']}/actions/artifacts/{artifacts[name]['id']}/zip"],
                               check=True, stdout=output)
            actual = "sha256:" + digest(packed)
            require(actual == expected, f"artifact {name} of run {args.run} is {actual}, recorded {expected}")
            with zipfile.ZipFile(packed) as archive:
                archive.extractall(Path(args.directory) / ("" if single else name))
        print(f"{name} is artifact {artifacts[name]['id']} of run {args.run}")


def verify_run(args):
    repository, sha = os.environ["GITHUB_REPOSITORY"], os.environ["GITHUB_SHA"]
    require(args.run.isdigit(), f"input run id {args.run!r} is not numeric")
    run = api(f"repos/{repository}/actions/runs/{args.run}")
    require(type(run.get("id")) is int and run["id"] == int(args.run), f"run id is {run.get('id')!r}, not {args.run}")
    require(run.get("path") == args.producer, f"run {args.run} is {run.get('path')!r}, not {args.producer!r}")
    seed = args.producer == STAGE1
    require(run.get("status") == "completed" or seed and args.practice and run.get("status") in ("queued", "in_progress"),
            f"run {args.run} is {run.get('status')!r}, not completed")
    head = run.get("head_sha")
    require(isinstance(head, str) and COMMIT.fullmatch(head), f"run {args.run} has revision {head!r}")
    if not seed:
        require(run.get("conclusion") == "success" or args.practice and run.get("conclusion") == "failure",
                f"run {args.run} is {run.get('conclusion')!r}, not successful")
    artifacts = newest_artifacts(args.run)
    names, optional = list(args.artifacts), []
    if seed and not args.practice:
        for name in args.artifacts:
            require(name in BUILT_LLVM, f"{name} is not a stage 1 compiler")
            names.append(BUILT_LLVM[name])
    if seed:
        inputs, same_pins = seed_inputs(head, sha, args.practice)
        if args.practice and same_pins:
            optional = [BUILT_LLVM[name] for name in args.artifacts if name in BUILT_LLVM]
    digests = {name: usable_digest(args.run, artifacts, name) for name in names + optional
               if name not in optional or name in artifacts}
    data = {"run_id": int(args.run), "path": args.producer, "head_sha": head, "artifacts": digests}
    if seed:
        data["inputs"] = inputs
    if args.practice:
        data["practice"] = True
        if seed:
            warn_of_another_commit(data)
    write_object(args.output, data)
    for name, value in digests.items():
        print(f"{name} {value}")


def seed_artifacts(seed, builder, practice):
    compiler = f"tonic-{builder}"
    llvm = BUILT_LLVM[compiler]
    return [compiler, llvm] if not practice or llvm in seed["artifacts"] else [compiler]


def check_seed(data, builder, practice):
    seed = data.get("seed")
    require(isinstance(seed, dict) and set(seed) == {"run_id", "head_sha", "inputs", "artifacts"},
            "seed fields are invalid")
    require(type(seed["run_id"]) is int and seed["run_id"] > 0, "seed run id is invalid")
    for key, pattern in (("head_sha", COMMIT), ("inputs", SHA256)):
        require(isinstance(seed[key], str) and pattern.fullmatch(seed[key]), f"seed {key} is invalid")
    artifacts = seed["artifacts"]
    require(isinstance(artifacts, dict), "seed artifacts are not an object")
    names = seed_artifacts(seed, builder, practice)
    require(set(artifacts) == set(names), f"seed artifacts are not {names}")
    for name, value in artifacts.items():
        require(isinstance(value, str) and ARTIFACT.fullmatch(value), f"seed digest of {name} is invalid")
    return seed


def write_raw(args):
    builder, target = BUILDERS[args.host]
    seed = read_object(args.seed)
    require(seed.get("path") == STAGE1, "the seed did not come from stage 1")
    require_kind(args.practice, seed)
    names = seed_artifacts(seed, builder, args.practice)
    for name in names:
        require(name in seed["artifacts"], f"the seed has no {name}")
    write_object(args.output, dict(this_run(args.practice), builder=builder, host=args.host, target=target, seed={
        "run_id": seed["run_id"],
        "head_sha": seed["head_sha"],
        "inputs": seed["inputs"],
        "artifacts": {name: seed["artifacts"][name] for name in names},
    }))


def check_raw(args):
    builder, target = BUILDERS[args.host]
    data = read_object(args.metadata)
    require_kind(args.practice, data)
    expect(data, dict(expected_run(args.practice, data), builder=builder, host=args.host, target=target), {"seed"})
    check_seed(data, builder, args.practice)


def checksum(archive):
    try:
        fields = Path(f"{archive}.sha256").read_text(encoding="utf-8").split()
    except OSError as error:
        raise SystemExit(f"provenance: missing checksum: {error}")
    actual = digest(archive)
    require(fields == [actual, Path(archive).name], f"checksum of {archive} does not match")
    return actual


def write_manifest(args):
    builder = BUILDERS[args.host][0]
    data = dict(this_run(args.practice), builder=builder, host=args.host,
                compiler=digest(args.compiler), archive=checksum(args.archive),
                seed=check_seed(read_object(args.metadata), builder, args.practice))
    require_kind(args.practice, data, args.archive, args.output)
    write_object(args.output, data)


def check_manifest(args):
    data = read_object(args.manifest)
    require_kind(args.practice, data, args.archive, args.manifest)
    root = Path(args.compiler).resolve().parent.name
    require(Path(args.archive).name in (f"{root}.tar.xz", f"{root}.zip"), f"{args.archive} contains {root}")
    builder = BUILDERS[args.host][0]
    expect(data, dict(expected_run(args.practice, data), builder=builder, host=args.host,
                      compiler=digest(args.compiler), archive=checksum(args.archive)), {"seed"})
    seed = check_seed(data, builder, args.practice)
    if args.practice:
        warn_of_another_commit(seed)


def parts_in(workflow, host):
    row = re.search(r"""^ +part: \$\{\{ fromJSON\(endsWith\(inputs\.host, '-windows'\) && '([^']*)' \|\| '([^']*)'\) \}\}$""", workflow, re.MULTILINE)
    if row:
        parts = json.loads(row[1 if host.endswith("-windows") else 2])
        require("test" in parts and len(set(parts)) == len(parts) and not re.search(r"\bpart: (?!\$)", workflow), f"the workflow has test parts {parts}")
        return parts
    if "matrix.part" not in workflow:
        return ["test"]
    parts = re.findall(r"^ +- \{ part: ([a-z]+),", workflow, re.MULTILINE)
    require("test" in parts and len(set(parts)) == len(re.findall(r"\bpart: (?!\$)", workflow)), f"the workflow has test parts {parts}")
    return parts


def parts_of(commit):
    fetch(commit)
    workflow = git("show", f"{commit}:{TEST_HOST}")
    return {host: parts_in(workflow, host) for host in BUILDERS}


def require_green(run_id, producer, names=None):
    repository = os.environ["GITHUB_REPOSITORY"]
    run = api(f"repos/{repository}/actions/runs/{run_id}")
    require(run.get("id") == run_id and run.get("path") == producer, f"run {run_id} is {run.get('path')!r}, not {producer!r}")
    require(run.get("status") == "completed", f"run {run_id} is {run.get('status')!r}, not completed")
    require(run.get("conclusion") == "success", f"run {run_id} is {run.get('conclusion')!r}, not successful")
    jobs = [job for page in api(f"repos/{repository}/actions/runs/{run_id}/jobs?filter=latest&per_page=100", paginate=True)
            for job in page["jobs"]]
    for job in jobs:
        optional = producer in (STAGE1, CHECK) and job["name"].endswith(tuple(f" / {name}" for name in SKIPPED)) and job["conclusion"] == "skipped"
        require(job["conclusion"] == "success" or optional, f"{job['name']} of run {run_id} is {job['conclusion']!r}, not successful")
    parts = dict.fromkeys(BUILDERS, PARTS) if producer == STAGE2 else parts_of(run["head_sha"]) if producer in (STAGE1, CHECK) else {}
    for name in names or [f"{host} / {part}" for host in sorted(parts) for part in parts[host]] + ["compare"] + ["compiler"] * (producer == CHECK):
        found = [job for job in jobs if job["name"] == name or job["name"].endswith(f" / {name}")]
        require(len(found) == 1, f"run {run_id} has {len(found)} jobs named {name}")
    return run


def require_long_run(commit):
    # A landing tests only what its change can break. Main's run after it is the one that tests everything.
    query = f"head_sha={commit}&branch=main&event=push&per_page=100"
    runs = [run for run in api(f"repos/{os.environ['GITHUB_REPOSITORY']}/actions/workflows/check.yml/runs?{query}")["workflow_runs"]
            if (run.get("path"), run.get("head_sha"), run.get("event")) == (CHECK, commit, "push")]
    require(runs, f"main's long run never tested {commit}")
    run = green_long_run(max(run["id"] for run in runs))
    require(run["head_sha"] == commit, f"run {run['id']} is not main's long run of {commit}")
    warn_of_repeats("main's long run", run)
    require_macs(run)


def green_long_run(run_id):
    run = require_green(run_id, CHECK)
    require(run.get("event") == "push", f"run {run_id} is not main's long run")
    require_main(run)
    return run


def print_long_run(args):
    print(green_long_run(args.run)["head_sha"])


def require_macs(tested):
    # Main's long run leaves the tests that other hosts repeat to this one, which takes its compilers.
    path = f"repos/{os.environ['GITHUB_REPOSITORY']}/actions/workflows/macs.yml/runs?branch=main&per_page=100"
    runs = [run for page in api(path, paginate=True) for run in page["workflow_runs"]
            if (run.get("path"), run.get("display_title")) == (MACS, f"macs {tested['id']}") and
            run.get("event") in ("workflow_run", "workflow_dispatch")]
    require(runs, f"the Macs never ran all their tests on the compilers of run {tested['id']}")
    newest = max(run["id"] for run in runs)
    macs = api(f"repos/{os.environ['GITHUB_REPOSITORY']}/actions/runs/{newest}")
    # The workflows are of main's head and the scripts of the tested commit, so the parts of both must have run.
    ours, theirs = parts_of(macs["head_sha"]), parts_of(tested["head_sha"])
    names = [f"{host} / {part}" for host in sorted(BUILDERS) if host.endswith("-macos") for part in sorted({*ours[host], *theirs[host]})]
    macs = require_green(newest, MACS, [*names, "aarch64-macos / changed", "compare", "tested"])
    require_main(macs)
    require(macs["created_at"] >= tested["run_started_at"], f"run {newest} tested an earlier attempt of run {tested['id']}")
    warn_of_repeats("the Macs' run", macs)


def warn_of_repeats(name, run):
    if run.get("run_attempt", 1) > 1:
        for line in attempts.repeated(attempts_of(run)):
            warn(f"A job of {name} ran more than once", line)


def attempts_of(run):
    path = f"repos/{os.environ['GITHUB_REPOSITORY']}/actions/runs/{run['id']}/attempts"
    return [[job for page in api(f"{path}/{attempt}/jobs?per_page=100", paginate=True) for job in page["jobs"]]
            for attempt in range(1, run["run_attempt"] + 1)]


def verify_tested(host, data, history, results):
    tested = read_object(results / f"results-{host}" / "build.json")
    require(tested == data, f"the tests of {host} ran on another package")
    features = read_object(results / f"results-{host}-features" / "features.json")
    require(features.get("compiler") == data.get("compiler"), f"the features of {host} ran on another package")
    for part, evidence in (("test", read_object(results / f"results-{host}" / "update.json")), ("features", features)):
        attempt = evidence.get("attempt")
        found = attempts.faults(host, history, data.get("attempt"), int(attempt) if str(attempt).isdigit() else attempt, part)
        require(not found, f"{host}: {'; '.join(found)}")


def require_main(run):
    require(run.get("head_branch") == "main", f"run {run['id']} is of {run.get('head_branch')!r}, not of main")
    state = api(f"repos/{os.environ['GITHUB_REPOSITORY']}/compare/{run['head_sha']}...main").get("status")
    require(state in ("ahead", "identical"), f"{run['head_sha']} of run {run['id']} is not on main")


def verify_archive(host, directory, data):
    suffix = ".zip" if host.endswith("-windows") else ".tar.xz"
    names = sorted(path.name for path in directory.iterdir())
    archive = next((name for name in names if name.endswith(suffix)), "")
    version = re.fullmatch(re.escape(f"tonic-{host}-") + "(.+)" + re.escape(suffix), archive)
    require(version and release_version(version[1]) and names == sorted((archive, f"{archive}.sha256", f"tonic-{host}.build.json")),
            f"{directory} holds {names}, not one package of {host}")
    require(checksum(directory / archive) == data.get("archive"), f"{archive} is not the archive that its manifest names")
    return version[1]


def verify_release(args):
    require(args.run.isdigit(), f"input run id {args.run!r} is not numeric")
    run = require_green(int(args.run), STAGE2)
    require_main(run)
    require_long_run(run["head_sha"])
    history = attempts_of(run)
    seeds, versions = set(), set()
    for host, (builder, _) in sorted(BUILDERS.items()):
        path = Path(args.manifests) / f"tonic-{host}" / f"tonic-{host}.build.json"
        data = read_object(path)
        require_kind(False, data, path)
        expected = {"id": run["id"], "path": STAGE2, "head_sha": run["head_sha"], "builder": builder, "host": host}
        for key, value in expected.items():
            require(data.get(key) == value, f"{path} {key} is {data.get(key)!r}, expected {value!r}")
        versions.add(verify_archive(host, path.parent, data))
        verify_tested(host, data, history, Path(args.results))
        seeds.add(check_seed(data, builder, False)["run_id"])
    require(len(seeds) == 1, f"the hosts were built from different seeds: {sorted(seeds)}")
    require(len(versions) == 1, f"the hosts have different versions: {sorted(versions)}")
    require_main(require_green(seeds.pop(), STAGE1))
    warn_of_old_profiles(run["head_sha"])
    for line in attempts.repeated(history):
        warn("A job ran more than once", line)
    print(f"every job of run {args.run}, of its seed, of main's long run and of the Macs passed")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--practice", action="store_true")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("version").set_defaults(run_command=print_version)
    command = commands.add_parser("long-run")
    command.add_argument("run", type=int)
    command.set_defaults(run_command=print_long_run)
    command = commands.add_parser("verify-run")
    command.add_argument("run")
    command.add_argument("producer")
    command.add_argument("output")
    command.add_argument("artifacts", nargs="+")
    command.set_defaults(run_command=verify_run)
    command = commands.add_parser("fetch")
    command.add_argument("run")
    command.add_argument("name")
    command.add_argument("directory")
    command.set_defaults(run_command=fetch_artifacts)
    for name, function, paths in (("write-raw", write_raw, ("seed", "output")),
                                  ("check-raw", check_raw, ("metadata",)),
                                  ("write-manifest", write_manifest, ("metadata", "compiler", "archive", "output")),
                                  ("check-manifest", check_manifest, ("compiler", "archive", "manifest"))):
        command = commands.add_parser(name)
        command.add_argument("host", choices=sorted(BUILDERS))
        for path in paths:
            command.add_argument(path)
        command.set_defaults(run_command=function)
    args = parser.parse_args()
    args.run_command(args)


if __name__ == "__main__":
    main()
