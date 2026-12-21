#!/usr/bin/env python3
import argparse
import copy
import fnmatch
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
WORKFLOWS = REPO / ".github" / "workflows"
ACTION = REPO / ".github" / "actions" / "package" / "action.yml"
TEST_ASSET = "a" * 64
OTHER_ASSET = "b" * 64
SHA = "0123456789abcdef0123456789abcdef01234567"

SUFFIXES = ["am", "xm", "al", "xl", "aw", "xw"]
HOSTS = {
    "am": "aarch64-macos",
    "xm": "x86_64-macos",
    "al": "aarch64-linux",
    "xl": "x86_64-linux",
    "aw": "aarch64-windows",
    "xw": "x86_64-windows",
}
BUILD_META = {
    "am": {"builder": "aarch64-macos", "host": "aarch64-macos", "target": "aarch64-macos", "runner": "macos-15"},
    "xm": {"builder": "aarch64-macos", "host": "x86_64-macos", "target": "x86_64-macos", "runner": "macos-15"},
    "al": {"builder": "aarch64-linux", "host": "aarch64-linux", "target": "aarch64-linux-musl", "runner": "ubuntu-24.04-arm"},
    "xl": {"builder": "x86_64-linux", "host": "x86_64-linux", "target": "x86_64-linux-musl", "runner": "ubuntu-24.04"},
    "aw": {"builder": "aarch64-windows", "host": "aarch64-windows", "target": "aarch64-windows-gnu", "runner": "windows-11-arm"},
    "xw": {"builder": "x86_64-windows", "host": "x86_64-windows", "target": "x86_64-windows-gnu", "runner": "windows-2025"},
}
TEST_RUNNERS = {
    "am": "macos-15",
    "xm": "macos-15-intel",
    "al": "ubuntu-24.04-arm",
    "xl": "ubuntu-24.04",
    "aw": "windows-11-arm",
    "xw": "windows-2025",
}
MAC = {"am", "xm"}
ALL_JOBS = ["mac_tools"] + [f"build_{s}" for s in SUFFIXES] + [f"pkg_{s}" for s in SUFFIXES] + [
    f"test_{s}" for s in SUFFIXES
] + ["compare"]
DIGEST_STEP = "Compare digests across hosts"


class GraphError(Exception):
    pass


def require(condition, message):
    if not condition:
        raise GraphError(message)


def load_yaml(path):
    try:
        import yaml
    except ImportError:
        yaml = None
    if yaml is not None:
        data = yaml.safe_load(path.read_text())
        return data
    ruby = shutil.which("ruby")
    if ruby is None:
        raise GraphError(f"no YAML parser available for {path}")
    proc = subprocess.run(
        [ruby, "-ryaml", "-rjson", "-e", "puts JSON.generate(YAML.load_file(ARGV[0]))", str(path)],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise GraphError(f"YAML parse failed for {path}: {proc.stderr.strip()}")
    return json.loads(proc.stdout)


def steps(job):
    value = job.get("steps", [])
    return value if isinstance(value, list) else []


def step_named(doc, job_id, name):
    for index, step in enumerate(steps(doc["jobs"][job_id])):
        if step.get("name") == name:
            return index, step
    raise GraphError(f"{job_id} has no step named {name!r}")


def step_using(doc, job_id, uses):
    found = []
    for index, step in enumerate(steps(doc["jobs"][job_id])):
        if step.get("uses") == uses:
            found.append((index, step))
    return found


def env_of(obj):
    env = obj.get("env", {})
    return env if isinstance(env, dict) else {}


def text(value):
    return "" if value is None else str(value)


def needs_of(job):
    needs = job.get("needs", [])
    if isinstance(needs, str):
        return [needs]
    if isinstance(needs, list):
        return list(needs)
    return []


def check_cycle(jobs):
    visiting = []
    done = set()

    def visit(name):
        if name in visiting:
            raise GraphError("cycle in job graph: " + " -> ".join(visiting + [name]))
        if name in done:
            return
        visiting.append(name)
        for need in needs_of(jobs[name]):
            require(need in jobs, f"{name} needs unknown job {need}")
            visit(need)
        visiting.pop()
        done.add(name)

    for name in jobs:
        visit(name)


def check_checkout(doc, job_id):
    found = step_using(doc, job_id, "actions/checkout@v4")
    require(found, f"{job_id} does not use actions/checkout@v4")
    for _, step in found:
        require(
            step.get("with", {}).get("ref") == "${{ github.sha }}",
            f"{job_id} does not check out the dispatch SHA",
        )


def validate_triggers(doc):
    triggers = doc.get("on", doc.get("true"))
    require(isinstance(triggers, dict), "stage2 has no workflow_dispatch trigger")
    dispatch = triggers.get("workflow_dispatch")
    require(isinstance(dispatch, dict), "stage2 has no workflow_dispatch trigger")
    inputs = dispatch.get("inputs", {})
    for name in ("run-id", "clang-run-id", "windows-clang-run-id"):
        item = inputs.get(name)
        require(isinstance(item, dict), f"stage2 input {name} is missing")
        require(item.get("required") is True, f"stage2 input {name} must be required")
        require(item.get("type") == "string", f"stage2 input {name} must be a string")
    compare = inputs.get("compare-link", {})
    require(compare.get("type") == "boolean" and compare.get("default") is False,
            "stage2 compare-link input changed")


def validate_package_action(action):
    require(action.get("runs", {}).get("using") == "composite", "package action is not composite")
    inputs = action.get("inputs", {})
    for name in ("host", "builder", "raw", "metadata"):
        require(inputs.get(name, {}).get("required") is True, f"package action input {name} must be required")
    require(inputs.get("version", {}).get("default") == "0.0.1", "package action version default")
    packed = [step for step in action["runs"]["steps"] if "run" in step]
    require(len(packed) == 1, "package action must have one run step")
    step = packed[0]
    require(step.get("shell") == "bash", "package action step must use bash")
    script = step.get("run", "")
    for fragment in (
        "./package \"$host\" \"$version\" dist/tree",
        ".github/workflows/stage2.yml",
        "\"id\": int(run_id)",
        "\"path\": \".github/workflows/stage2.yml\"",
        "\"head_sha\": sha",
        "\"attempt\": int(attempt)",
        "\"builder\": builder",
        "\"host\": host",
        "\"compiler\": compiler",
        "\"archive\": archive",
        "seed",
        "dist/tree/$exe",
        "sha256sum",
        "archive checksum mismatch",
        "raw metadata",
    ):
        require(fragment in script, f"package action is missing {fragment!r}")
    require("grep" not in script and "latest" not in script, "package action uses a selector instead of an exact input")


def collect_artifacts(doc, action_seed=None):
    produced = {}
    consumed = {}
    for job_id, job in doc["jobs"].items():
        for step in steps(job):
            uses = text(step.get("uses"))
            with_ = step.get("with", {}) if isinstance(step.get("with"), dict) else {}
            if uses.startswith("actions/upload-artifact@"):
                require(uses == "actions/upload-artifact@v4", f"{job_id} uses {uses}, expected v4")
                name = with_.get("name")
                require(isinstance(name, str) and "${{" not in name, f"{job_id} uploads an unresolved artifact name")
                if name in produced:
                    raise GraphError(f"artifact name collision: {name} produced by {produced[name]} and {job_id}")
                produced[name] = job_id
            elif uses.startswith("actions/download-artifact@"):
                require(uses == "actions/download-artifact@v4", f"{job_id} uses {uses}, expected v4")
                name = with_.get("name")
                pattern = with_.get("pattern")
                if isinstance(name, str):
                    require("${{" not in name, f"{job_id} downloads an unresolved artifact name")
                    consumed.setdefault(job_id, []).append(name)
                elif isinstance(pattern, str):
                    require(pattern.endswith("*") or "*" in pattern, f"{job_id} has an invalid artifact pattern")
                    consumed.setdefault(job_id, []).append(pattern)
                else:
                    raise GraphError(f"{job_id} has a download without name or pattern")
            elif uses == "./.github/actions/seed":
                host = with_.get("host")
                require(isinstance(host, str) and host, f"{job_id} seed action has no host")
                consumed.setdefault(job_id, []).append("input:tonic-" + host)
    for job_id, items in list(consumed.items()):
        expanded = []
        for item in items:
            if "*" in item:
                matches = sorted(name for name in produced if fnmatch.fnmatchcase(name, item))
                require(matches, f"{job_id} downloads unmatched artifact pattern {item}")
                expanded.extend(matches)
            else:
                expanded.append(item)
        consumed[job_id] = expanded
    return produced, consumed


def validate_stage2(doc, action, test_doc):
    jobs = doc.get("jobs")
    require(isinstance(jobs, dict), "stage2 has no jobs")
    require(set(jobs) == set(ALL_JOBS), "stage2 job set changed: " + ", ".join(sorted(set(jobs) ^ set(ALL_JOBS))))
    check_cycle(jobs)

    require(doc.get("name") == "stage2", "workflow name is not stage2")
    validate_triggers(doc)
    permissions = doc.get("permissions", {})
    require(permissions.get("contents") == "read" and permissions.get("actions") == "read",
            "stage2 permissions changed")

    for suffix in MAC:
        require(needs_of(jobs[f"build_{suffix}"]) == ["mac_tools"], f"build_{suffix} must need mac_tools only")
    for suffix in ("al", "xl", "aw", "xw"):
        require(needs_of(jobs[f"build_{suffix}"]) == [], f"global build barrier: build_{suffix} has needs")
    for suffix in SUFFIXES:
        require(needs_of(jobs[f"pkg_{suffix}"]) == [f"build_{suffix}"],
                f"global package barrier: pkg_{suffix} has needs {needs_of(jobs[f'pkg_{suffix}'])}")
        require(needs_of(jobs[f"test_{suffix}"]) == [f"pkg_{suffix}"],
                f"test_{suffix} must need pkg_{suffix} only")
    require(set(needs_of(jobs["compare"])) == {f"test_{s}" for s in SUFFIXES} and len(needs_of(jobs["compare"])) == 6,
            "compare must need all six test chains")
    require(jobs["compare"].get("if") == "${{ !cancelled() }}" and jobs["compare"].get("runs-on") == "ubuntu-24.04",
            "compare condition or runner changed")

    display = {}
    for job_id, job in jobs.items():
        name = text(job.get("name", job_id))
        require(name not in display, f"job name collision: {name}")
        display[name] = job_id
    require(jobs["mac_tools"].get("runs-on") == "macos-15", "mac_tools runner changed")
    require(jobs["mac_tools"].get("timeout-minutes") == 360, "mac_tools timeout changed")
    check_checkout(doc, "mac_tools")

    for suffix in SUFFIXES:
        meta = BUILD_META[suffix]
        job = jobs[f"build_{suffix}"]
        require(job.get("name") == f"build ({meta['builder']}, {meta['host']}, {meta['runner']})",
                f"build_{suffix} job name changed")
        require(job.get("runs-on") == meta["runner"], f"build_{suffix} runner changed")
        require(job.get("timeout-minutes") == 360, f"build_{suffix} timeout changed")
        require(job.get("defaults", {}).get("run", {}).get("shell") == "bash",
                f"build_{suffix} default shell changed")
        check_checkout(doc, f"build_{suffix}")
        env = env_of(job)
        require(env.get("TONIC_BUILD") == "${{ github.workspace }}/build/stage2",
                f"build_{suffix} TONIC_BUILD changed")
        require(env.get("TONIC_BUILDER") == meta["builder"], f"build_{suffix} builder env changed")
        require(env.get("TONIC_HOST") == meta["host"], f"build_{suffix} host env changed")
        require(env.get("TONIC_TARGET") == meta["target"], f"build_{suffix} target env changed")
        require(env.get("SEED_RUN_ID") == "${{ inputs.run-id }}", f"build_{suffix} seed run env changed")
        require(text(env.get("GIT_CONFIG_COUNT")) == "2" and
                env.get("GIT_CONFIG_KEY_0") == "core.autocrlf" and
                env.get("GIT_CONFIG_KEY_1") == "core.longpaths", f"build_{suffix} git env changed")

        index, verify = step_named(doc, f"build_{suffix}", "Verify the stage 1 seed run")
        venv = env_of(verify)
        require(venv.get("INPUT_RUN_ID") == "${{ inputs.run-id }}", f"build_{suffix} seed input changed")
        require(venv.get("PRODUCER_PATH") == ".github/workflows/stage1.yml", f"build_{suffix} seed producer changed")
        require(venv.get("REQUIRED_ARTIFACTS") == f"tonic-{meta['builder']}",
                f"build_{suffix} seed artifact does not match the builder")
        require(venv.get("REQUIRE_SAME_REVISION") == "1", f"build_{suffix} seed revision check changed")
        require("seed.json" in text(venv.get("OUTPUT_FILE")), f"build_{suffix} seed output changed")
        script = text(verify.get("run"))
        for fragment in ("INPUT_RUN_ID", "head_sha", "expired", "digest", "actions/runs/$INPUT_RUN_ID",
                         "conclusion", "REQUIRE_SAME_REVISION"):
            require(fragment in script, f"build_{suffix} seed verification missing {fragment}")

        if suffix in MAC:
            ref_index, ref_step = step_named(doc, f"build_{suffix}", "Verify the Clang reference run")
            renv = env_of(ref_step)
            require(renv.get("INPUT_RUN_ID") == "${{ inputs.clang-run-id }}",
                    f"build_{suffix} clang run input changed")
            require(renv.get("PRODUCER_PATH") == ".github/workflows/clang.yml",
                    f"build_{suffix} clang producer path changed")
            require(renv.get("REQUIRED_ARTIFACTS") == "clang-aarch64-macos clang-x86_64-macos",
                    f"build_{suffix} clang artifacts changed")
            require(renv.get("REQUIRE_SAME_REVISION") == "0",
                    f"build_{suffix} clang must accept any revision")
        if suffix == "xw":
            _, ref_step = step_named(doc, f"build_{suffix}", "Verify the Windows Clang reference run")
            renv = env_of(ref_step)
            require(renv.get("INPUT_RUN_ID") == "${{ inputs.windows-clang-run-id }}",
                    "build_xw Windows clang input changed")
            require(renv.get("PRODUCER_PATH") == ".github/workflows/clang-windows.yml",
                    "build_xw Windows clang producer path changed")
            require(renv.get("REQUIRED_ARTIFACTS") == "clang-x86_64-windows",
                    "build_xw Windows clang artifacts changed")
            require(renv.get("REQUIRE_SAME_REVISION") == "0",
                    "build_xw Windows clang must accept any revision")

        _, profile = step_named(doc, f"build_{suffix}", "Require the pinned training profile")
        pscript = text(profile.get("run"))
        require("profiles/$TONIC_TARGET.txt" in pscript and "profiles/$TONIC_TARGET.tar.xz" in pscript,
                f"build_{suffix} profile check changed")

        seeds = step_using(doc, f"build_{suffix}", "./.github/actions/seed")
        require(len(seeds) == 1, f"build_{suffix} seed action missing")
        with_ = seeds[0][1].get("with", {})
        require(with_.get("run-id") == "${{ inputs.run-id }}", f"build_{suffix} seed action run id changed")
        require(with_.get("host") == meta["builder"], f"build_{suffix} seed action uses wrong host")

        _, cross = step_named(doc, f"build_{suffix}", f"Cross-compile for {meta['host']}")
        require(env_of(cross).get("TONIC_KEEP_BUILD") == "${{ inputs.compare-link && '1' || '0' }}",
                f"build_{suffix} cross keep-build env changed")
        cross_script = text(cross.get("run"))
        require(cross_script == './cross "$TONIC_TARGET"', f"build_{suffix} cross command changed")

        if suffix in MAC:
            downloads = [step for step in steps(job) if step.get("uses") == "actions/download-artifact@v4"]
            require(any(step.get("with", {}).get("name") == "mac-tools" for step in downloads),
                    f"build_{suffix} does not download mac-tools")
            _, unpack = step_named(doc, f"build_{suffix}", "Verify and unpack the Mac helper tools")
            uenv = env_of(unpack)
            for key in ("MAC_TOOLS_DIGEST", "MAC_TOOLS_RUN_ID", "MAC_TOOLS_ATTEMPT", "MAC_TOOLS_REVISION",
                        "MAC_TOOLS_TAG", "MAC_TOOLS_COMMIT", "MAC_TOOLS_ARCH"):
                require("needs.mac_tools.outputs." in text(uenv.get(key)), f"build_{suffix} {key} not bound")
            uscript = text(unpack.get("run"))
            require(".github/scripts/mac-tools.sh verify-unpack" in uscript, f"build_{suffix} verify-unpack missing")
            require("tests/native-tools.sh --source-only" in uscript, f"build_{suffix} source-only missing")
            require(not any("tests/native-tools.sh --tools" in text(step.get("run")) for step in steps(job)),
                    f"build_{suffix} rebuilds helpers instead of using mac_tools")
        else:
            require(any("tests/native-tools.sh --tools" in text(step.get("run")) for step in steps(job)),
                    f"build_{suffix} does not build native tools")
            require(not any(step.get("with", {}).get("name") == "mac-tools"
                            for step in steps(job) if step.get("uses") == "actions/download-artifact@v4"),
                    f"build_{suffix} downloads mac-tools")

        relink = [step for step in steps(job) if step.get("name") == "Relink the control executable"]
        require(len(relink) == 1 and relink[0].get("if") == "inputs.compare-link",
                f"build_{suffix} control relink step missing")
        require(".github/scripts/control.sh relink true" in text(relink[0].get("run")),
                f"build_{suffix} control relink command changed")
        raw_upload = [step for step in steps(job) if step.get("uses") == "actions/upload-artifact@v4"
                      and step.get("with", {}).get("name") == f"raw-{meta['host']}"]
        require(len(raw_upload) == 1, f"build_{suffix} raw artifact upload missing")
        raw_path = text(raw_upload[0]["with"].get("path"))
        require(f"raw-{meta['host']}.tar" in raw_path and f"raw-{meta['host']}.json" in raw_path,
                f"build_{suffix} raw upload path changed")
        require(raw_upload[0]["with"].get("if-no-files-found") == "error",
                f"build_{suffix} raw upload must fail when missing")
        require(any("seed" in text(step.get("run")) and '"digest"' in text(step.get("run")) and
                    '"path": ".github/workflows/stage2.yml"' in text(step.get("run"))
                    for step in steps(job)), f"build_{suffix} raw metadata step missing")
        control = [step for step in steps(job) if step.get("uses") == "actions/upload-artifact@v4"
                   and step.get("with", {}).get("name") == f"control-{meta['host']}"]
        require(len(control) == 1 and control[0].get("if") == "inputs.compare-link",
                f"build_{suffix} control upload missing")
        if suffix in MAC:
            headers = [step for step in steps(job) if step.get("uses") == "actions/upload-artifact@v4"
                       and step.get("with", {}).get("name") == f"headers-{meta['host']}"]
            require(len(headers) == 1, f"build_{suffix} headers upload missing")
            require("prefix/include" in " ".join(text(step.get("run")) for step in steps(job)),
                    f"build_{suffix} headers tar does not use prefix/include")
        else:
            require(not any(step.get("with", {}).get("name", "").startswith("headers-")
                            for step in steps(job) if step.get("uses") == "actions/upload-artifact@v4"),
                    f"build_{suffix} must not upload headers")

    validate_package_action(action)

    for suffix in SUFFIXES:
        meta = BUILD_META[suffix]
        host = meta["host"]
        job_id = f"pkg_{suffix}"
        job = jobs[job_id]
        require(job.get("runs-on") == "ubuntu-24.04", f"{job_id} runner changed")
        check_checkout(doc, job_id)
        downloads = [step for step in steps(job) if step.get("uses") == "actions/download-artifact@v4"]
        require(len(downloads) == 1 and downloads[0]["with"].get("name") == f"raw-{host}" and
                downloads[0]["with"].get("path") == "raw", f"{job_id} does not download its own raw artifact")
        packages = step_using(doc, job_id, "./.github/actions/package")
        require(len(packages) == 1, f"{job_id} does not use the package action")
        with_ = packages[0][1].get("with", {})
        require(with_.get("host") == host and with_.get("builder") == meta["builder"],
                f"{job_id} package action host or builder changed")
        require(with_.get("raw") == f"raw/raw-{host}.tar" and
                with_.get("metadata") == f"raw/raw-{host}.json", f"{job_id} package inputs changed")
        uploads = [step for step in steps(job) if step.get("uses") == "actions/upload-artifact@v4"]
        require(len(uploads) == 1 and uploads[0]["with"].get("name") == f"tonic-{host}" and
                uploads[0]["with"].get("path") == "build/package/tonic-*" and
                uploads[0]["with"].get("if-no-files-found") == "error",
                f"{job_id} package upload changed")

    for suffix in SUFFIXES:
        meta = BUILD_META[suffix]
        host = meta["host"]
        job_id = f"test_{suffix}"
        job = jobs[job_id]
        require(job.get("runs-on") == TEST_RUNNERS[suffix], f"{job_id} runner changed")
        require(job.get("timeout-minutes") == 180, f"{job_id} timeout changed")
        require(job.get("defaults", {}).get("run", {}).get("shell") == "bash", f"{job_id} shell changed")
        check_checkout(doc, job_id)
        env = env_of(job)
        require(env.get("GH_TOKEN") == "${{ github.token }}" and
                text(env.get("TONIC_REAL_SECONDS")) == "20" and
                text(env.get("GIT_CONFIG_COUNT")) == "2" and
                env.get("GIT_CONFIG_KEY_0") == "core.autocrlf" and
                env.get("GIT_CONFIG_KEY_1") == "core.longpaths", f"{job_id} environment changed")
        require(env.get("TONIC_HOST") == host and env.get("TONIC_BUILDER") == meta["builder"],
                f"{job_id} host or builder env changed")
        require(env.get("TONIC_CONTROL") == f"control/control-{host}.tar", f"{job_id} control path changed")
        require(env.get("TONIC_COMPARE_LINK_INPUT") == "${{ inputs.compare-link }}",
                f"{job_id} compare-link env changed")

        verify_names = [step.get("name") for step in steps(job)
                        if text(step.get("name")).startswith("Verify the ") and "Clang reference run" in text(step.get("name"))]
        if suffix in MAC:
            require(verify_names == ["Verify the Clang reference run"], f"{job_id} Clang verification changed")
            _, clang = step_named(doc, job_id, "Verify the Clang reference run")
            cenv = env_of(clang)
            require(cenv.get("INPUT_RUN_ID") == "${{ inputs.clang-run-id }}" and
                    cenv.get("PRODUCER_PATH") == ".github/workflows/clang.yml" and
                    cenv.get("REQUIRED_ARTIFACTS") == "clang-aarch64-macos clang-x86_64-macos" and
                    cenv.get("OUTPUT_FILE") == "results/inputs.json" and
                    cenv.get("REQUIRE_SAME_REVISION") == "0",
                    f"{job_id} Clang reference inputs changed")
        elif suffix == "xw":
            require(verify_names == ["Verify the Windows Clang reference run"],
                    f"{job_id} Windows Clang verification changed")
            _, clang = step_named(doc, job_id, "Verify the Windows Clang reference run")
            cenv = env_of(clang)
            require(cenv.get("INPUT_RUN_ID") == "${{ inputs.windows-clang-run-id }}" and
                    cenv.get("PRODUCER_PATH") == ".github/workflows/clang-windows.yml" and
                    cenv.get("REQUIRED_ARTIFACTS") == "clang-x86_64-windows" and
                    cenv.get("OUTPUT_FILE") == "results/inputs.json" and
                    cenv.get("REQUIRE_SAME_REVISION") == "0",
                    f"{job_id} Windows Clang reference inputs changed")
        else:
            require(verify_names == [], f"{job_id} must not verify a workflow Clang run")

        downloads = [step for step in steps(job) if step.get("uses") == "actions/download-artifact@v4"]
        tonic_downloads = [step for step in downloads if step.get("with", {}).get("name") == f"tonic-{host}"]
        require(len(tonic_downloads) == 1 and tonic_downloads[0]["with"].get("path") == "dist",
                f"{job_id} does not download its package")
        control_downloads = [step for step in downloads if step.get("with", {}).get("name") == f"control-{host}"]
        require(len(control_downloads) == 1 and control_downloads[0].get("if") == "inputs.compare-link" and
                control_downloads[0]["with"].get("path") == "control", f"{job_id} control download changed")
        if suffix in MAC:
            headers_downloads = [step for step in downloads if step.get("with", {}).get("name") == f"headers-{host}"]
            require(len(headers_downloads) == 1, f"{job_id} Clang headers download missing")

        verify_index, verify = step_named(doc, job_id, "Verify the packaged release")
        require(verify.get("id") == "verify", f"{job_id} verify step id changed")
        vscript = text(verify.get("run"))
        for fragment in ("checksum", "manifest", "GITHUB_RUN_ID", "GITHUB_RUN_ATTEMPT", "GITHUB_SHA",
                         "compiler", "archive", "cmake -E tar xf", "extracted compiler"):
            require(fragment in vscript, f"{job_id} package verification missing {fragment}")
        install_index, install = step_named(doc, job_id, "Install the release")
        require(install.get("id") == "package", f"{job_id} install step id changed")
        require("steps.verify.outputs.tonic" in text(install.get("run")), f"{job_id} install does not use verify output")
        hosts = step_using(doc, job_id, "./.github/actions/test-host")
        require(len(hosts) == 1, f"{job_id} does not use the test-host action")
        host_index, host_step = hosts[0]
        require(verify_index < host_index and install_index < host_index,
                f"{job_id} runs tests before verifying or installing the package")
        hwith = host_step.get("with", {})
        require(hwith.get("host") == host, f"{job_id} test-host host changed")
        require(hwith.get("tonic") == "${{ steps.package.outputs.tonic }}" and
                hwith.get("archive") == "${{ steps.package.outputs.archive }}" and
                hwith.get("results") == "results", f"{job_id} test-host paths changed")
        require(hwith.get("clang-run-id") == "${{ inputs.clang-run-id }}",
                f"{job_id} test-host clang run id is not the package clang input")
        require(hwith.get("compare-link") == "${{ inputs.compare-link }}" and
                hwith.get("control") == "${{ env.TONIC_CONTROL }}", f"{job_id} test-host control inputs changed")
        require(hwith.get("bar-strict-update") in (True, "true"), f"{job_id} test-host must use strict updates")
        if suffix == "xw":
            require(hwith.get("windows-clang-run-id") == "${{ inputs.windows-clang-run-id }}",
                    f"{job_id} test-host Windows clang run id changed")
        if suffix in MAC:
            require(hwith.get("headers") == "${{ runner.temp }}/headers", f"{job_id} headers path changed")
            require(any("headers-artifact/headers-" in text(step.get("run")) and
                        "RUNNER_TEMP/headers" in text(step.get("run"))
                        for step in steps(job)), f"{job_id} does not unpack headers")
        else:
            require(not hwith.get("headers"), f"{job_id} must not pass headers")
        failure = [step for step in steps(job) if step.get("name") == "Record the failure stage"]
        require(len(failure) == 1 and failure[0].get("if") == "failure()" and
                "failure-stage" in text(failure[0].get("run")) and
                ".durations.tsv" in text(failure[0].get("run")), f"{job_id} failure stage step changed")
        results = [step for step in steps(job) if step.get("uses") == "actions/upload-artifact@v4"
                   and step.get("with", {}).get("name") == f"results-{host}"]
        require(len(results) == 1 and results[0].get("if") == "always()" and
                results[0]["with"].get("path") == "results" and
                results[0]["with"].get("if-no-files-found") == "error",
                f"{job_id} results upload changed")

    compare = jobs["compare"]
    check_checkout(doc, "compare")
    _, reject = step_named(doc, "compare", "Reject failed source generators")
    require("tests/update-failures.sh" in text(reject.get("run")), "compare fixture step changed")
    _, corrupt = step_named(doc, "compare", "Reject corrupted measurements")
    require("tests/bar/test_scoreboard.py" in text(corrupt.get("run")), "compare fixture step changed")
    downloads = [step for step in steps(compare) if step.get("uses") == "actions/download-artifact@v4"]
    require(len(downloads) == 1 and downloads[0]["with"].get("pattern") == "results-*" and
            downloads[0]["with"].get("path") == "results" and "!cancelled()" in text(downloads[0].get("if")),
            "compare does not download all results artifacts")
    _, collect = step_named(doc, "compare", "Collect build measurements")
    cenv = env_of(collect)
    require(cenv.get("BUILD_RUN_ID") == "${{ github.run_id }}" and
            cenv.get("GH_TOKEN") == "${{ github.token }}" and "tests/bar/ci.sh collect" in text(collect.get("run")),
            "compare build measurement collection changed")
    _, publish = step_named(doc, "compare", "Publish the scoreboard")
    pscript = text(publish.get("run"))
    require("tests/bar.sh --summary --live" in pscript and "scoreboard.md" in pscript and
            "$GITHUB_STEP_SUMMARY" in pscript, "compare live scoreboard publish changed")
    scoreboard = [step for step in steps(compare) if step.get("uses") == "actions/upload-artifact@v4"
                  and step.get("with", {}).get("name") == "scoreboard"]
    require(len(scoreboard) == 1, "compare scoreboard upload missing")
    spath = text(scoreboard[0]["with"].get("path"))
    require("scoreboard.md" in spath and "run.json" in spath and "cores-*" in spath,
            "compare scoreboard upload path changed")
    _, digest = step_named(doc, "compare", DIGEST_STEP)
    _, test_digest = step_named(test_doc, "compare", DIGEST_STEP)
    require(text(digest.get("run")) == text(test_digest.get("run")),
            "stage2 and test digest comparison scripts differ")
    _, chains = step_named(doc, "compare", "Require all six test chains")
    cenv = env_of(chains)
    for suffix in SUFFIXES:
        require(cenv.get(f"RESULT_{suffix.upper()}") == f"${{{{ needs.test_{suffix}.result }}}}",
                f"compare chain result for {suffix} changed")
    chain_script = text(chains.get("run"))
    require("success" in chain_script and "failure-stage" not in chain_script and
            "results/results-$host" in chain_script and "exit $status" in chain_script,
            "compare chain validation changed")

    produced, consumed = collect_artifacts(doc)
    check_artifacts(doc, produced, consumed)


def check_artifacts(doc, produced, consumed):
    expected = {"mac-tools": "mac_tools", "scoreboard": "compare"}
    for suffix in SUFFIXES:
        meta = BUILD_META[suffix]
        host = meta["host"]
        expected[f"raw-{host}"] = f"build_{suffix}"
        expected[f"control-{host}"] = f"build_{suffix}"
        expected[f"tonic-{host}"] = f"pkg_{suffix}"
        expected[f"results-{host}"] = f"test_{suffix}"
        if suffix in MAC:
            expected[f"headers-{host}"] = f"build_{suffix}"
    require(produced == expected, "artifact producers changed: " + json.dumps(produced, sort_keys=True))
    require(consumed.get("build_am", []) == ["input:tonic-aarch64-macos", "mac-tools"] and
            consumed.get("build_xm", []) == ["input:tonic-aarch64-macos", "mac-tools"],
            "Mac build inputs changed")
    for suffix in ("al", "xl", "aw", "xw"):
        meta = BUILD_META[suffix]
        require(consumed.get(f"build_{suffix}") == [f"input:tonic-{meta['builder']}"],
                f"build_{suffix} seed consumption changed")
    for suffix in SUFFIXES:
        meta = BUILD_META[suffix]
        host = meta["host"]
        require(consumed.get(f"pkg_{suffix}") == [f"raw-{host}"],
                f"pkg_{suffix} does not consume only its own raw artifact")
        test_consumed = consumed.get(f"test_{suffix}", [])
        require(f"tonic-{host}" in test_consumed and f"control-{host}" in test_consumed,
                f"test_{suffix} inputs changed")
        if suffix in MAC:
            require(f"headers-{host}" in test_consumed, f"test_{suffix} headers input missing")
    require(consumed.get("compare") == sorted(f"results-{HOSTS[s]}" for s in SUFFIXES),
            "compare must download all six results artifacts")


def validate_test_workflow(doc):
    triggers = doc.get("on", doc.get("true"))
    require(isinstance(triggers, dict), "test.yml has no triggers")
    call = triggers.get("workflow_call", {})
    inputs = call.get("inputs", {})
    require(inputs.get("run-id", {}).get("type") == "string", "test.yml workflow_call run-id missing")
    for retired in ("build-run-id", "clang-run-id", "windows-clang-run-id"):
        require(retired not in inputs, f"test.yml still accepts {retired}")
    dispatch = triggers.get("workflow_dispatch", {}).get("inputs", {})
    require("run-id" in dispatch and "release" in dispatch, "test.yml dispatch inputs changed")
    require("clang-run-id" not in dispatch and "windows-clang-run-id" not in dispatch,
            "test.yml still dispatches Clang references")
    jobs = doc.get("jobs", {})
    require(set(jobs) == {"test", "compare"}, "test.yml job set changed")
    for job_id in ("test", "compare"):
        check_checkout(doc, job_id)
        for step in steps(jobs[job_id]):
            require("inputs.clang-run-id" not in text(step), "test.yml still uses clang-run-id")
            require("inputs.windows-clang-run-id" not in text(step), "test.yml still uses windows-clang-run-id")
            require("inputs.build-run-id" not in text(step), "test.yml still uses build-run-id")
    test_steps = [step.get("name") for step in steps(jobs["test"])]
    for name in ("Fetch tonic", "Version", "Check compiler and archive commands", "Determinism", "Programs",
                 "UBSan", "ASan", "TSan", "Real projects", "Report"):
        require(name in test_steps, f"test.yml missing {name}")
    require(not any(name == "Measure R1 through R7" for name in test_steps),
            "test.yml still runs the release scoreboard")
    compare = jobs["compare"]
    _, reject = step_named(doc, "compare", "Reject failed source generators")
    require("tests/update-failures.sh" in text(reject.get("run")), "test.yml fixture step changed")
    _, corrupt = step_named(doc, "compare", "Reject corrupted measurements")
    require("tests/bar/test_scoreboard.py" in text(corrupt.get("run")), "test.yml fixture step changed")
    require(not any(step.get("uses") == "actions/upload-artifact@v4" and
                    step.get("with", {}).get("name") == "scoreboard" for step in steps(compare)),
            "test.yml still publishes a release scoreboard")
    require(step_named(doc, "compare", DIGEST_STEP)[1], "test.yml missing digest comparison")


def validate_workflows_all(workflows, action):
    for name, doc in workflows.items():
        require(isinstance(doc, dict), f"{name} did not parse as a mapping")
        for job in doc.get("jobs", {}).values():
            if not isinstance(job, dict):
                continue
            for step in steps(job):
                uses = text(step.get("uses"))
                if uses.startswith("actions/upload-artifact@") or uses.startswith("actions/download-artifact@"):
                    require(uses.endswith("@v4"), f"{name} uses {uses}, expected v4")
    require("bar.yml" not in workflows, "bar.yml must be retired")
    require("stage2.yml" in workflows and "test.yml" in workflows and "stage1.yml" in workflows,
            "missing workflow")
    stage2 = workflows["stage2.yml"]
    test = workflows["test.yml"]
    validate_test_workflow(test)
    validate_stage2(stage2, action, test)
    stage1 = workflows["stage1.yml"]
    call = stage1["jobs"].get("test", {})
    require(call.get("uses") == "./.github/workflows/test.yml",
            "stage1 no longer calls test.yml")
    require(call.get("with", {}).get("run-id") == "${{ github.run_id }}",
            "stage1 call to test.yml changed")


def artifact_table(doc):
    produced = {}
    consumed = {}
    for job_id, job in doc["jobs"].items():
        for step in steps(job):
            uses = text(step.get("uses"))
            with_ = step.get("with", {}) if isinstance(step.get("with"), dict) else {}
            if uses == "actions/upload-artifact@v4":
                produced.setdefault(job_id, []).append(with_.get("name"))
            elif uses == "actions/download-artifact@v4":
                if "name" in with_:
                    consumed.setdefault(job_id, []).append(with_["name"])
                elif "pattern" in with_:
                    consumed.setdefault(job_id, []).append(with_["pattern"])
            elif uses == "./.github/actions/seed":
                consumed.setdefault(job_id, []).append("input:tonic-" + text(with_.get("host")))
    names = {name for values in produced.values() for name in values}
    for job_id, items in list(consumed.items()):
        expanded = []
        for item in items:
            if "*" in item:
                expanded.extend(sorted(name for name in names if fnmatch.fnmatchcase(name, item)))
            else:
                expanded.append(item)
        consumed[job_id] = expanded
    return produced, consumed


def parse_docs():
    docs = {}
    for path in sorted(WORKFLOWS.glob("*.yml")):
        docs[path.name] = load_yaml(path)
    action = load_yaml(ACTION)
    return docs, action


def run_command(cmd, cwd, env):
    proc = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True)
    return proc


def base_env(home):
    env = dict(os.environ)
    env.pop("GITHUB_OUTPUT", None)
    env["HOME"] = str(home)
    return env


def run_fixtures(docs, action):
    stage2 = docs["stage2.yml"]
    test = docs["test.yml"]
    failures = []

    def reject(label, mutate):
        broken = copy.deepcopy(stage2)
        mutate(broken)
        try:
            validate_stage2(broken, action, test)
        except GraphError as error:
            print(f"fixture {label}: rejected ({error})")
            return
        failures.append(label)

    def cycle(doc):
        doc["jobs"]["build_am"]["needs"] = ["mac_tools", "pkg_am"]
    reject("cycle", cycle)

    def build_barrier(doc):
        doc["jobs"]["build_al"]["needs"] = ["mac_tools"]
    reject("global build barrier", build_barrier)

    def package_barrier(doc):
        doc["jobs"]["pkg_am"]["needs"] = ["build_am", "build_xm"]
    reject("global package barrier", package_barrier)

    def artifact_collision(doc):
        upload = next(step for step in doc["jobs"]["build_xm"]["steps"]
                      if step.get("uses") == "actions/upload-artifact@v4"
                      and step.get("with", {}).get("name") == "raw-x86_64-macos")
        extra = copy.deepcopy(upload)
        extra["with"]["name"] = "raw-aarch64-macos"
        doc["jobs"]["build_xm"]["steps"].append(extra)
    reject("artifact name collision", artifact_collision)

    def job_collision(doc):
        doc["jobs"]["test_xm"]["name"] = doc["jobs"]["build_am"]["name"]
    reject("job name collision", job_collision)

    def wrong_seed(doc):
        for step in doc["jobs"]["build_xm"]["steps"]:
            if step.get("uses") == "./.github/actions/seed":
                step["with"]["host"] = "x86_64-macos"
    reject("wrong seed", wrong_seed)

    def wrong_target(doc):
        doc["jobs"]["build_al"]["env"]["TONIC_TARGET"] = "aarch64-linux"
    reject("wrong target", wrong_target)

    def wrong_producer(doc):
        step_named(doc, "test_am", "Verify the Clang reference run")[1]["env"]["PRODUCER_PATH"] = ".github/workflows/clang-windows.yml"
    reject("wrong producer path", wrong_producer)

    # Input run verification rejects a wrong SHA, digest, expiry and producer path.
    verify_run_script = step_named(docs["stage2.yml"], "build_am", "Verify the stage 1 seed run")[1]["run"]

    def verify_producer_fixture(expect_ok, label, run_data, artifacts_data, require_same="1",
                                producer=".github/workflows/stage1.yml", required="tonic-aarch64-macos",
                                output_name="seed.json"):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            fake_bin = work / "bin"
            fake_bin.mkdir()
            run_file = work / "run.json"
            artifacts_file = work / "artifacts.json"
            run_file.write_text(json.dumps(run_data))
            artifacts_file.write_text(json.dumps(artifacts_data))
            gh = fake_bin / "gh"
            gh.write_text(
                "#!/bin/sh\n"
                'case "$*" in\n'
                '  *"/artifacts"*) cat "$FAKE_ARTIFACTS" ;;\n'
                '  *) cat "$FAKE_RUN" ;;\n'
                "esac\n"
            )
            gh.chmod(0o755)
            env = base_env(work)
            env.update(
                PATH=f"{fake_bin}:{env['PATH']}",
                FAKE_RUN=str(run_file),
                FAKE_ARTIFACTS=str(artifacts_file),
                RUNNER_TEMP=str(work / "temp"),
                GITHUB_REPOSITORY="isaac-mason/tonic",
                INPUT_RUN_ID="123",
                PRODUCER_PATH=producer,
                REQUIRED_ARTIFACTS=required,
                REQUIRE_SAME_REVISION=require_same,
                GITHUB_SHA=SHA,
                OUTPUT_FILE=str(work / output_name),
                GH_TOKEN="token",
            )
            (work / "temp").mkdir()
            proc = run_command(["bash", "-c", verify_run_script], work, env)
            if expect_ok:
                if proc.returncode != 0 or not (work / output_name).is_file():
                    failures.append(label)
                    print(f"fixture {label}: unexpectedly failed: {proc.stderr.strip()}")
                else:
                    print(f"fixture {label}: accepted")
            elif proc.returncode == 0:
                failures.append(label)
                print(f"fixture {label}: was accepted")
            else:
                print(f"fixture {label}: rejected ({proc.stderr.strip().splitlines()[-1] if proc.stderr.strip() else 'nonzero'})")

    good_run = {"id": 123, "path": ".github/workflows/stage1.yml", "head_sha": SHA,
                "status": "completed", "conclusion": "success"}
    good_artifacts = {"artifacts": [{"name": "tonic-aarch64-macos", "expired": False,
                                     "digest": "sha256:" + TEST_ASSET}]}
    verify_producer_fixture(True, "valid producer run", good_run, good_artifacts)
    bad_run = dict(good_run, head_sha="f" * 40)
    verify_producer_fixture(False, "wrong producer SHA", bad_run, good_artifacts)
    red_seed = dict(good_run, conclusion="failure")
    verify_producer_fixture(True, "stage 1 seed with a red test job", red_seed, good_artifacts)
    running_seed = dict(good_run, status="in_progress", conclusion=None)
    verify_producer_fixture(False, "stage 1 seed still running", running_seed, good_artifacts)
    bad_digest = {"artifacts": [{"name": "tonic-aarch64-macos", "expired": False, "digest": "bad"}]}
    verify_producer_fixture(False, "wrong artifact digest", good_run, bad_digest)
    expired = {"artifacts": [{"name": "tonic-aarch64-macos", "expired": True, "digest": "sha256:" + TEST_ASSET}]}
    verify_producer_fixture(False, "expired artifact", good_run, expired)
    wrong_path = dict(good_run, path=".github/workflows/stage2.yml")
    verify_producer_fixture(False, "wrong producer path", wrong_path, good_artifacts)

    clang_required = "clang-aarch64-macos clang-x86_64-macos"
    clang_run = {"id": 123, "path": ".github/workflows/clang.yml", "head_sha": "f" * 40,
                 "status": "completed", "conclusion": "success"}
    clang_artifacts = {"artifacts": [
        {"name": "clang-aarch64-macos", "expired": False, "digest": "sha256:" + TEST_ASSET},
        {"name": "clang-x86_64-macos", "expired": False, "digest": "sha256:" + OTHER_ASSET},
    ]}
    clang_args = dict(require_same="0", producer=".github/workflows/clang.yml",
                      required=clang_required, output_name="clang.json")
    verify_producer_fixture(True, "Clang run at another revision", clang_run, clang_artifacts, **clang_args)
    verify_producer_fixture(False, "Clang run as stage 1 seed", clang_run, clang_artifacts,
                            require_same="1", producer=".github/workflows/clang.yml",
                            required=clang_required, output_name="clang.json")
    failed_clang = dict(clang_run, conclusion="failure")
    verify_producer_fixture(False, "failed Clang producer", failed_clang, clang_artifacts, **clang_args)
    expired_clang = {"artifacts": [
        {"name": "clang-aarch64-macos", "expired": True, "digest": "sha256:" + TEST_ASSET},
        {"name": "clang-x86_64-macos", "expired": False, "digest": "sha256:" + OTHER_ASSET},
    ]}
    verify_producer_fixture(False, "expired Clang producer", clang_run, expired_clang, **clang_args)
    wrong_clang_path = dict(clang_run, path=".github/workflows/stage1.yml")
    verify_producer_fixture(False, "wrong Clang producer path", wrong_clang_path, clang_artifacts, **clang_args)

    # Package metadata and packaging verification on tiny fake trees.
    action_script = action["runs"]["steps"][0]["run"]
    verify_release_script = step_named(stage2, "test_am", "Verify the packaged release")[1]["run"]

    def sha256_bytes(data):
        return hashlib.sha256(data).hexdigest()

    def package_case(host, builder, extension, executable):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            for name in ("package", "LICENSE", "NOTICES", "README.md"):
                shutil.copy2(REPO / name, work / name)
            (work / "cmake").mkdir()
            shutil.copy2(REPO / "cmake" / "tonic.cmake", work / "cmake" / "tonic.cmake")
            (work / "package").chmod(0o755)
            tree = work / "input" / "tree"
            (tree / "lib").mkdir(parents=True)
            (tree / executable).write_bytes(b"#!/bin/sh\necho fake\n")
            (tree / "lib" / "marker").write_text("lib\n")
            raw_tar = work / f"raw-{host}.tar"
            subprocess.run(["tar", "-cf", str(raw_tar), "-C", str(tree), "."], check=True)
            raw_json = work / f"raw-{host}.json"
            raw_data = {
                "id": 9001,
                "path": ".github/workflows/stage2.yml",
                "head_sha": SHA,
                "attempt": 3,
                "builder": builder,
                "host": host,
                "target": host if "macos" in host else host + ("-musl" if "linux" in host else "-gnu"),
                "seed": {
                    "run_id": 77,
                    "artifact": f"tonic-{builder}",
                    "digest": "sha256:" + OTHER_ASSET,
                },
            }
            raw_json.write_text(json.dumps(raw_data))
            env = base_env(work)
            env.update(
                HOST=host,
                BUILDER=builder,
                RAW=str(raw_tar),
                RAW_METADATA=str(raw_json),
                VERSION="0.0.1",
                GITHUB_RUN_ID="9001",
                GITHUB_RUN_ATTEMPT="3",
                GITHUB_SHA=SHA,
                TONIC_BUILD=str(work / "build"),
            )
            proc = run_command(["bash", "-c", action_script], work, env)
            if proc.returncode != 0:
                failures.append(f"package action {host}")
                print(f"fixture package action {host}: failed: {proc.stderr.strip()}")
                return
            out = work / "build" / "package"
            manifest = out / f"tonic-{host}.build.json"
            if not manifest.is_file():
                failures.append(f"package manifest {host}")
                print(f"fixture package manifest {host}: missing")
                return
            data = json.loads(manifest.read_text())
            expected_keys = {"id", "path", "head_sha", "attempt", "builder", "host", "compiler", "archive"}
            archive = out / f"tonic-{host}-0.0.1.{extension}"
            if set(data) != expected_keys or type(data["id"]) is not int or type(data["attempt"]) is not int:
                failures.append(f"package manifest fields {host}")
                print(f"fixture package manifest fields {host}: bad {data}")
                return
            if data["id"] != 9001 or data["attempt"] != 3 or data["path"] != ".github/workflows/stage2.yml" or \
                    data["head_sha"] != SHA or data["builder"] != builder or data["host"] != host:
                failures.append(f"package manifest identity {host}")
                print(f"fixture package manifest identity {host}: mismatch")
                return
            if data["compiler"] != sha256_bytes((tree / executable).read_bytes()):
                failures.append(f"package compiler digest {host}")
                print(f"fixture package compiler digest {host}: mismatch")
                return
            if not archive.is_file() or data["archive"] != sha256_bytes(archive.read_bytes()):
                failures.append(f"package archive digest {host}")
                print(f"fixture package archive digest {host}: mismatch")
                return
            checksum = (out / f"tonic-{host}-0.0.1.{extension}.sha256").read_text().split()[0]
            if checksum != data["archive"]:
                failures.append(f"package checksum {host}")
                print(f"fixture package checksum {host}: mismatch")
                return
            dist = work / "dist"
            dist.mkdir(exist_ok=True)
            shutil.copy2(archive, dist / archive.name)
            shutil.copy2(out / f"tonic-{host}-0.0.1.{extension}.sha256", dist / (archive.name + ".sha256"))
            shutil.copy2(manifest, dist / manifest.name)
            verify_env = base_env(work)
            verify_env.update(
                TONIC_HOST=host,
                TONIC_BUILDER=builder,
                TONIC_COMPARE_LINK_INPUT="false",
                TONIC_CONTROL=f"control/control-{host}.tar",
                GITHUB_RUN_ID="9001",
                GITHUB_RUN_ATTEMPT="3",
                GITHUB_SHA=SHA,
                GITHUB_OUTPUT=str(work / "output.txt"),
            )
            (work / "output.txt").write_text("")
            proc = run_command(["bash", "-c", verify_release_script], work, verify_env)
            if proc.returncode != 0 or not any(line.startswith("tonic=") for line in (work / "output.txt").read_text().splitlines()):
                failures.append(f"verify release {host}")
                print(f"fixture verify release {host}: failed: {proc.stderr.strip()}")
                return
            print(f"fixture package metadata {host}: ok")

            for label, mutate in (
                ("wrong manifest SHA", lambda d: d.update(head_sha="f" * 40)),
                ("wrong manifest attempt", lambda d: d.update(attempt=4)),
                ("wrong compiler digest", lambda d: d.update(compiler="0" * 64)),
                ("wrong archive digest", lambda d: d.update(archive="1" * 64)),
            ):
                copy_manifest = json.loads(manifest.read_text())
                mutate(copy_manifest)
                (dist / manifest.name).write_text(json.dumps(copy_manifest))
                (work / "output.txt").write_text("")
                proc = run_command(["bash", "-c", verify_release_script], work, verify_env)
                if proc.returncode == 0:
                    failures.append(f"{label} {host}")
                    print(f"fixture {label} {host}: was accepted")
                else:
                    print(f"fixture {label} {host}: rejected")
                shutil.copy2(manifest, dist / manifest.name)
            checksum_file = dist / (archive.name + ".sha256")
            saved_checksum = checksum_file.read_text()
            checksum_file.write_text("0" * 64 + "  " + archive.name + "\n")
            proc = run_command(["bash", "-c", verify_release_script], work, verify_env)
            if proc.returncode == 0:
                failures.append(f"wrong checksum {host}")
                print(f"fixture wrong checksum {host}: was accepted")
            else:
                print(f"fixture wrong checksum {host}: rejected")
            checksum_file.write_text(saved_checksum)
            bad_raw = dict(raw_data, head_sha="e" * 40)
            raw_json.write_text(json.dumps(bad_raw))
            proc = run_command(["bash", "-c", action_script], work, env)
            if proc.returncode == 0:
                failures.append(f"wrong raw SHA {host}")
                print(f"fixture wrong raw SHA {host}: was accepted")
            else:
                print(f"fixture wrong raw SHA {host}: rejected")

    package_case("aarch64-macos", "aarch64-macos", "tar.xz", "tonic")
    package_case("x86_64-windows", "x86_64-windows", "zip", "tonic.exe")

    # Digest comparison on synthetic results rejects a missing result.
    digest_script = step_named(stage2, "compare", DIGEST_STEP)[1]["run"]
    hosts = list(HOSTS.values())

    def digest_case(present_hosts, label, expect_ok):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            for host in present_hosts:
                target = work / "results" / f"results-{host}"
                target.mkdir(parents=True)
                (target / "determinism.txt").write_text("a b c\n")
                (target / "programs.txt").write_text("p t passed 1\n")
                for name in ("ubsan", "asan", "tsan"):
                    (target / f"{name}.txt").write_text("t p passed digest\n")
            env = base_env(work)
            env["GITHUB_STEP_SUMMARY"] = str(work / "summary")
            env["GITHUB_RUN_ID"] = "1"
            proc = run_command(["bash", "-c", digest_script], work, env)
            if (proc.returncode == 0) == expect_ok:
                print(f"fixture digest {label}: {'ok' if expect_ok else 'rejected'}")
            else:
                failures.append(f"digest {label}")
                print(f"fixture digest {label}: unexpected exit {proc.returncode}")

    digest_case(hosts, "six hosts", True)
    digest_case(hosts[:-1], "missing result", False)

    # Compare chain validation rejects failed, skipped, cancelled and missing chains.
    chain_script = step_named(stage2, "compare", "Require all six test chains")[1]["run"]

    def chain_case(results, label, expect_ok):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            for host in hosts:
                (work / "results" / f"results-{host}").mkdir(parents=True)
            env = base_env(work)
            env["GITHUB_STEP_SUMMARY"] = str(work / "summary")
            for suffix in SUFFIXES:
                env[f"RESULT_{suffix.upper()}"] = results.get(suffix, "success")
            if "missing" in results:
                shutil.rmtree(work / "results" / f"results-{results['missing']}")
            proc = run_command(["bash", "-c", chain_script], work, env)
            if (proc.returncode == 0) == expect_ok:
                print(f"fixture chain {label}: {'ok' if expect_ok else 'rejected'}")
            else:
                failures.append(f"chain {label}")
                print(f"fixture chain {label}: unexpected exit {proc.returncode}")

    chain_case({}, "all success", True)
    chain_case({"am": "failure"}, "failed chain", False)
    chain_case({"xm": "skipped"}, "skipped chain", False)
    chain_case({"al": "cancelled"}, "cancelled chain", False)
    chain_case({"missing": "x86_64-windows"}, "missing result", False)

    if failures:
        raise GraphError("fixtures passed unexpectedly: " + ", ".join(failures))
    print("fixtures: all rejection cases behaved")


def lint_status():
    actionlint = shutil.which("actionlint")
    if actionlint is None:
        return "actionlint: not installed; YAML parsed (ruby/psych), workflow lint not run"
    proc = subprocess.run([actionlint, *sorted(str(path) for path in WORKFLOWS.glob("*.yml"))],
                          capture_output=True, text=True)
    if proc.returncode != 0:
        raise GraphError("actionlint failed:\n" + proc.stdout + proc.stderr)
    return "actionlint: clean"


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args(argv)
    try:
        docs, action = parse_docs()
        validate_workflows_all(docs, action)
        produced, consumed = artifact_table(docs["stage2.yml"])
        print(lint_status())
        print("stage2: 20 jobs")
        for job_id in ALL_JOBS:
            job = docs["stage2.yml"]["jobs"][job_id]
            need = needs_of(job)
            print(
                f"{job_id} needs={need} runs-on={job.get('runs-on')} "
                f"produces={produced.get(job_id, [])} consumes={consumed.get(job_id, [])}"
            )
        if args.dry_run:
            run_fixtures(docs, action)
        else:
            run_fixtures(docs, action)
    except GraphError as error:
        print(f"graph: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
