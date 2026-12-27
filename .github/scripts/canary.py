#!/usr/bin/env python3
import argparse
import os
import subprocess
import tarfile
import tempfile
import zipfile
from datetime import datetime, timezone
from pathlib import Path

import provenance
import release
from provenance import BUILDERS, CHECK, api, digest, git, read_object, require, write_object

DIRECTORY = Path("canary")
FILES = DIRECTORY / "packages"
PLAN = DIRECTORY / "plan.json"
ADDED = ("LICENSE", "NOTICES", "README.md", "cmake/tonic.cmake")


def version_of(commit):
    require(provenance.COMMIT.fullmatch(commit) and git("rev-parse", "HEAD").strip() == commit, "not at the tested commit")
    date = datetime.fromtimestamp(int(git("show", "-s", "--format=%ct", commit)), timezone.utc)
    return f"0.0.0-canary-{date:%Y%m%d}-{commit[:8]}"


def decide(repository, commit, version):
    current = Path("version").read_text().removesuffix("\n")
    require(provenance.release_version(current), f"{current!r} is not a version to release")
    tag = f"v{version}"
    releases = [item for page in api(f"repos/{repository}/releases?per_page=100", paginate=True) for item in page]
    published = {item["tag_name"] for item in releases if not item["draft"]}
    if f"v{current}" not in published:
        print(f"No canary: v{current} has no release yet.")
        return None
    if tag in published:
        print(f"No canary: {tag} exists already.")
        return None
    entries = api(f"repos/{repository}/contents/.github?ref=main")
    workflows = next(entry["sha"] for entry in entries if entry["name"] == "workflows")
    if workflows != git("rev-parse", f"{commit}:.github/workflows").strip():
        print(f"No canary: main's workflows differ from those of {commit}.")
        return None
    refs = api(f"repos/{repository}/git/matching-refs/tags/{tag}")
    require(all(ref["ref"] != f"refs/tags/{tag}" for ref in refs), f"{tag} already names a tag without a release")
    return next((item for item in releases if item["tag_name"] == tag), {})


def contents(directory):
    return {str(path.relative_to(directory)): ("link", os.readlink(path)) if path.is_symlink() else digest(path)
            for path in directory.rglob("*") if path.is_symlink() or not path.is_dir()}


def package(host, version, artifact):
    name, checksum, _ = release.files_of(host, version)
    with tempfile.TemporaryDirectory() as scratch:
        tree = Path(scratch) / "tested"
        with tarfile.open(artifact) as source:
            source.extractall(tree, filter="data")
        expected = contents(tree)
        expected.update({path: digest(path) for path in ADDED})
        if not host.endswith("-windows"):
            for linker in Path("cmake/linker-names.txt").read_text().split():
                expected[linker] = ("link", "tonic")
        subprocess.run(["./package", host, version, tree], check=True)
        archive = Path("build/package") / name
        provenance.checksum(archive)
        unpacked = Path(scratch) / "unpacked"
        if name.endswith(".zip"):
            with zipfile.ZipFile(archive) as source:
                source.extractall(unpacked)
        else:
            with tarfile.open(archive) as source:
                source.extractall(unpacked, filter="data")
        folder = f"tonic-{host}-{version}"
        actual = contents(unpacked)
        require(actual == {f"{folder}/{path}": value for path, value in expected.items()},
                f"{name} differs from the tested files")
        archive.rename(FILES / name)
        (archive.parent / checksum).rename(FILES / checksum)


def packages(run_id, commit, version, repository):
    run = provenance.require_green(run_id, CHECK)
    require(run["head_sha"] == commit and run["event"] == "push" and run["head_branch"] == "main" and
            run["head_repository"]["full_name"] == repository, f"run {run_id} is not a push to this repository's main at {commit}")
    if decide(repository, commit, version) is None:
        return
    FILES.mkdir(parents=True)
    with tempfile.TemporaryDirectory() as directory:
        provenance.fetch_artifacts(argparse.Namespace(run=str(run_id), name="tonic-*", directory=directory, practice=False))
        for host in sorted(BUILDERS):
            artifact = Path(directory) / f"tonic-{host}" / f"tonic-{host}.tar"
            require(artifact.is_file(), f"run {run_id} has no {artifact.name}")
            package(host, version, artifact)
    files = {path.name: {"sha256": digest(path)} for path in sorted(FILES.iterdir())}
    write_object(PLAN, {"run": run_id, "commit": commit, "files": files})
    print("| file | sha256 |\n| --- | --- |")
    for name, entry in files.items():
        print(f"| {name} | {entry['sha256']} |")
    with open(os.environ["GITHUB_OUTPUT"], "a") as output:
        print("ready=true", file=output)


def notes(repository, run_id, commit):
    return f"""First-stage tonic from {commit}, tested by [run {run_id}](https://github.com/{repository}/actions/runs/{run_id}).

This canary has no profile training or speed measurements.
On Linux it needs glibc 2.38 and the system's libstdc++ (Ubuntu 24.04 or newer). A release runs on any Linux.
Expect larger downloads."""


def publish(run_id, commit, version, repository):
    tag = f"v{version}"
    require(tag.startswith("v0.0.0-canary-"), f"refusing to publish {tag}")
    plan = read_object(PLAN)
    require((plan["run"], plan["commit"]) == (run_id, commit), "the packages are of another run")
    names = {name for host in BUILDERS for name in release.files_of(host, version)[:2]}
    require(plan["files"].keys() == names, "expected an archive and checksum for each host")
    require({path.name for path in FILES.iterdir()} == names, "unexpected package contents")
    release.check_files(argparse.Namespace(plan=PLAN, directory=FILES))
    draft = decide(repository, commit, version)
    if draft is None:
        return
    flags = ["--prerelease", "--latest=false", "--target", commit]
    if draft:
        require(draft["target_commitish"] == commit, f"the draft of {tag} is of another commit")
        names -= {asset["name"] for asset in draft["assets"]}
    else:
        subprocess.run(["gh", "release", "create", tag, "--draft", *flags, "--title", tag,
                        "--notes", notes(repository, run_id, commit)], check=True)
    if names:
        subprocess.run(["gh", "release", "upload", tag, *(FILES / name for name in sorted(names))], check=True)
    subprocess.run(["gh", "release", "download", tag, "--dir", "uploaded"], check=True)
    release.check_files(argparse.Namespace(plan=PLAN, directory="uploaded"))
    subprocess.run(["gh", "release", "edit", tag, "--draft=false", *flags], check=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=("packages", "publish"))
    parser.add_argument("run", type=int)
    parser.add_argument("commit")
    args = parser.parse_args()
    function = packages if args.command == "packages" else publish
    function(args.run, args.commit, version_of(args.commit), os.environ["GITHUB_REPOSITORY"])


if __name__ == "__main__":
    main()
