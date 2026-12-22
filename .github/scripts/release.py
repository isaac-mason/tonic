#!/usr/bin/env python3
import argparse
import os
import re
from pathlib import Path

import provenance
import speed
from provenance import BUILDERS, api, digest, read_object, require, write_object

SPEED = ".github/workflows/speed.yml"
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+")


def files_of(host, version):
    archive = f"tonic-{host}-{version}{'.zip' if host.endswith('-windows') else '.tar.xz'}"
    return archive, f"{archive}.sha256", f"tonic-{host}.build.json"


def check_speed(args, manifests):
    require(args.speed_run.isdigit(), "the run has no speed comparison: give the id of its speed run")
    provenance.require_green(int(args.speed_run), SPEED, [f"speed ({host})" for host in sorted(BUILDERS)])
    baselines = set()
    for host, manifest in manifests.items():
        path = Path(args.speeds) / f"speed-{host}" / f"speed-{host}.json"
        data = read_object(path)
        require(data.get("host") == host, f"{path} is of {data.get('host')!r}")
        for key in ("id", "head_sha", "archive"):
            require(data["new"].get(key) == manifest[key], f"{path} measured another package: {key} is {data['new'].get(key)!r}")
        baselines.add((data["old"]["id"], data["old"]["head_sha"]))
        found = speed.faults(data["times"])
        require(not found, f"{host}: {'; '.join(found)}")
        print(speed.table(host, data["times"]) + "\n")
        for change in speed.slower(data["times"]):
            provenance.warn(f"{host} is slower", change)
    require(len(baselines) == 1, f"the hosts were compared with different runs: {sorted(baselines)}")
    baseline, commit = baselines.pop()
    require(baseline != int(args.run), f"run {args.run} was compared with itself")
    print(f"Compared with run {baseline} at {commit}.\n")


def check_unused(version):
    repository = os.environ["GITHUB_REPOSITORY"]
    tag = f"v{version}"
    found = [ref["ref"] for ref in api(f"repos/{repository}/git/matching-refs/tags/{tag}")]
    require(f"refs/tags/{tag}" not in found, f"the tag {tag} exists already")
    releases = [entry["tag_name"] for page in api(f"repos/{repository}/releases?per_page=100", paginate=True) for entry in page]
    require(tag not in releases, f"the release {tag} exists already")


def plan(args):
    require(VERSION.fullmatch(args.version), f"{args.version!r} is not a version")
    provenance.verify_release(args)
    manifests, files = {}, {}
    for host in sorted(BUILDERS):
        directory = Path(args.manifests) / f"tonic-{host}"
        names = files_of(host, args.version)
        found = sorted(path.name for path in directory.iterdir())
        require(found == sorted(names), f"{directory} holds {found}, expected {sorted(names)}")
        manifests[host] = read_object(directory / names[2])
        require(provenance.checksum(directory / names[0]) == manifests[host].get("archive"),
                f"{names[0]} is not the archive that its manifest names")
        files.update((name, {"sha256": digest(directory / name), "size": (directory / name).stat().st_size}) for name in names)
    attempts = {manifest.get("attempt") for manifest in manifests.values()}
    commit = manifests["x86_64-linux"]["head_sha"]
    check_speed(args, manifests)
    state = api(f"repos/{os.environ['GITHUB_REPOSITORY']}/compare/{commit}...main").get("status")
    require(state in ("ahead", "identical"), f"{commit} is not on main")
    check_unused(args.version)
    write_object(args.output, {"tag": f"v{args.version}", "commit": commit, "run": int(args.run), "files": files})
    print(f"Would publish v{args.version} at {commit} from run {args.run}, attempts {sorted(attempts)}:\n")
    print("| file | bytes | sha256 |\n| --- | ---: | --- |")
    for name, entry in sorted(files.items()):
        print(f"| {name} | {entry['size']} | {entry['sha256']} |")


def approved(_):
    repository, run, owner = (os.environ[name] for name in ("GITHUB_REPOSITORY", "GITHUB_RUN_ID", "GITHUB_REPOSITORY_OWNER"))
    for review in api(f"repos/{repository}/actions/runs/{run}/approvals"):
        environments = [environment["name"] for environment in review["environments"]]
        if review["state"] == "approved" and "release" in environments and review["user"]["login"] == owner:
            print(f"{owner} approved this release")
            return
    raise SystemExit(f"release: {owner} has not approved run {run}, so nothing is uploaded")


def check_files(args):
    planned = read_object(args.plan)["files"]
    paths = {path.name: path for path in Path(args.directory).rglob("*") if path.is_file()}
    require(paths.keys() == planned.keys(), f"{args.directory} holds {sorted(paths)}, expected {sorted(planned)}")
    for name, path in sorted(paths.items()):
        require(digest(path) == planned[name]["sha256"], f"{name} is not the file that was checked")
    print(f"all {len(paths)} files are the ones that were checked")


def main():
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(required=True)
    for name, function, arguments in (("plan", plan, ("run", "speed_run", "version", "manifests", "speeds", "output")),
                                      ("approved", approved, ()),
                                      ("check-files", check_files, ("plan", "directory"))):
        command = commands.add_parser(name)
        for argument in arguments:
            command.add_argument(argument)
        command.set_defaults(run_command=function)
    args = parser.parse_args()
    args.run_command(args)


if __name__ == "__main__":
    main()
