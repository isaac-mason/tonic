#!/usr/bin/env python3
import argparse
import fnmatch
import json
import os
import re
import subprocess
from pathlib import Path

from provenance import BUILDERS, CHECK, api, require

ROOT = Path(__file__).resolve().parents[2]
# These need a stage 2 package or a reference clang, which no landing has.
LATER = {"update", "plugin", "control", "reference", "commands", "bar"}
# The phases of a row link much the same pieces, so one job that shares them does far less than a job for each.
JOBS = (
    ("cxx", "rc", "ubsan", "asan", "tsan", "runtimes"),
    ("frontend", "upstream-driver"),
    ("cmake-ar", "build-systems"),
    ("programs", "run-programs", "cache-programs"),
    ("cache", "determinism"),
    ("cache-all",),
    ("pieces",),
    ("real",),
)
# test-host.sh runs this phase on no other host.
DRIVER_HOSTS = {"aarch64-macos", "x86_64-linux", "aarch64-linux"}
SHORT = {"frontend", "build-systems", "cxx", "asan", "ubsan"}


# compare reads what these print.
COMPARED = {"build-systems", "cache-programs", "determinism", "programs", "run-programs", "cxx", "ubsan", "asan", "tsan", "runtimes", "real"}
WORDS = {"most", "whole"}


def phases_of_scripts(text):
    known = set(re.findall(r"\brun_phase ([\w-]+) phase_", text)) - {"short", "install", "version"}
    reached = {}
    for name, body in re.findall(r"^phase_(\w+)\(\) \{\n(.*?)^\}", text, re.MULTILINE | re.DOTALL):
        name = name.replace("_", "-")
        for script in re.findall(r"\btests/[\w./-]+\.(?:sh|py)\b", body):
            if name != "short":
                reached.setdefault(script, set()).add(name)
    return known - LATER, {script: names & known for script, names in reached.items() if not names & LATER}


def table_of(text, known):
    rows, leaves = [], {}
    for line in text.splitlines():
        if not line or line.startswith("#"):
            continue
        pattern, *columns = (part.strip() for part in line.split("|"))
        host = pattern.removeprefix("leaves ") if pattern.startswith("leaves ") else None
        phases = set() if columns[:1] == ["-"] else set(columns[0].split()) if columns else set()
        hosts = set(columns[1].split()) if len(columns) == 2 else set()
        require(pattern and 1 <= len(columns) <= 2 - bool(host) and (phases or columns == ["-"]), f"reach.txt: {line!r} is no row")
        require(phases <= known or not host and phases in [{word} for word in WORDS], f"reach.txt: {line!r} names a phase that is not there")
        require({host or "x86_64-macos"} | hosts <= set(BUILDERS), f"reach.txt: {line!r} names a host that is not there")
        if host:
            leaves[host] = phases
        else:
            rows.append((pattern, phases, hosts))
    return rows, leaves


def reach(paths, table, scripts):
    known, reached = phases_of_scripts(scripts)
    rows, _ = table_of(table, known)
    found = {}
    for path in paths:
        row = next((row[1:] for row in rows if fnmatch.fnmatchcase(path, row[0])), None)
        # A change to the workflows can break what decides this.
        if path.startswith(".github/") and not path.startswith(".github/tests/"):
            row = None
        elif row is None and path in reached:
            row = ({"most"} if reached[path] & COMPARED else reached[path], set())
        found[path] = row or ({"whole"}, set())
    return found


def jobs_of(phases):
    if phases & {"programs", "run-programs"}:
        phases = phases | {"programs", "run-programs"}
    jobs = [" ".join(phase for phase in job if phase in phases) for job in JOBS]
    # These phases hold all that the short test runs.
    return [*([] if SHORT <= phases else ["short"]), *filter(None, jobs)]


def jobs_of_hosts(rows, leaves):
    jobs = {}
    for host in BUILDERS:
        phases = set()
        for reached, hosts in rows:
            phases |= reached if host in hosts else reached - leaves.get(host, set())
        if host not in DRIVER_HOSTS:
            phases -= {"upstream-driver"}
        jobs[host] = jobs_of(phases)
    return jobs


def plan(args):
    def git(*command):
        return subprocess.run(["git", *command], cwd=ROOT, check=True, stdout=subprocess.PIPE, text=True).stdout

    base = git("merge-base", args.main, "HEAD").strip()
    require(base == git("rev-parse", args.main).strip(), "main has moved: bring this branch onto it first")
    # Without --no-renames a moved file would show only its new name.
    paths = [path for path in git("diff", "--name-only", "--no-renames", "-z", base, "HEAD").split("\0") if path]
    require(paths, "this commit changes nothing")
    table, scripts = (ROOT / ".github/reach.txt").read_text(), (ROOT / ".github/scripts/test-host.sh").read_text()
    found = reach(paths, table, scripts)
    for path, (phases, _) in found.items():
        print(f"{path}: {' '.join(sorted(phases)) or 'nothing more'}")
    reached = set().union(*(phases for phases, _ in found.values()))
    # What was red may be out of reach of the change that repairs it.
    run = "whole" if args.repairs or "whole" in reached else "most" if "most" in reached else "short"
    jobs = {}
    if run == "short":
        jobs = jobs_of_hosts(found.values(), table_of(table, phases_of_scripts(scripts)[0])[1])
        for host in sorted(jobs):
            print(f"{host} runs: {'; '.join(jobs[host])}")
    print(f"this landing runs: {run}")
    with open(args.output, "a", encoding="utf-8") as output:
        output.write(f"run={run}\njobs={json.dumps(jobs)}\n")


def failed(repository, run):
    if run["status"] == "completed" and run["conclusion"] != "cancelled":
        return run["conclusion"] != "success"
    # A second attempt lists only its own jobs, so what made it necessary is no longer seen.
    if run["run_attempt"] > 1:
        return True
    # A run that a newer head replaced had no machine yet and says nothing. One that was stopped halfway is not green.
    pages = api(f"repos/{repository}/actions/runs/{run['id']}/jobs?filter=latest&per_page=100", paginate=True)
    bad = any(job["runner_id"] and job["conclusion"] not in (None, "success", "skipped") for page in pages for job in page["jobs"])
    return True if bad else None


def gate(args):
    repository = os.environ["GITHUB_REPOSITORY"]
    runs = api(f"repos/{repository}/actions/workflows/check.yml/runs?branch=main&event=push&per_page=50")["workflow_runs"]
    for run in sorted(runs, key=lambda run: run["run_number"], reverse=True):
        red = failed(repository, run) if run["path"] == CHECK else None
        if red is None:
            continue
        if red:
            require(args.repairs == str(run["id"]),
                    f"main is red in run {run['id']}: only a landing that names it as the run it repairs may go on")
            print(f"this landing repairs run {run['id']}")
        else:
            require(not args.repairs, f"main is green in run {run['id']}: there is no red run to repair")
            print(f"main is green in run {run['id']}, at {run['head_sha']}")
        return
    require(False, "main has no finished long run to go by")


def main():
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(required=True)
    command = commands.add_parser("plan")
    command.add_argument("main")
    command.add_argument("output")
    command.add_argument("repairs")
    command.set_defaults(run_command=plan)
    command = commands.add_parser("gate")
    command.add_argument("repairs")
    command.set_defaults(run_command=gate)
    args = parser.parse_args()
    args.run_command(args)


if __name__ == "__main__":
    main()
