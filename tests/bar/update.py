import argparse
import json
import os
import re
import sys
from pathlib import Path

COMPONENTS = set("llvm glibc musl mingw linux macos zlib zstd sqlite box2d".split())
SHA = re.compile("[0-9a-f]{64}")
COMMIT = re.compile("[0-9a-f]{40}")
BINDINGS = (("run", "GITHUB_RUN_ID"), ("attempt", "GITHUB_RUN_ATTEMPT"), ("sha", "GITHUB_SHA"))


def validate_logs(directory):
    directory = Path(directory)
    errors = []
    try:
        update = (directory / "update.log").read_text(errors="replace")
    except OSError:
        errors.append("R7 components")
        update = ""
    components = re.findall(r"^ok: (\w+)$", update, re.M)
    complete = set(components) == COMPONENTS and len(components) == len(COMPONENTS)
    complete &= not re.search(r"^(differs|failed):", update, re.M)
    if not complete:
        errors.append("R7 components")
    try:
        code = int((directory / "update.exit").read_text().strip())
    except (OSError, ValueError):
        errors.append("R7 update")
        code = "invalid"
    else:
        if code != 0:
            errors.append("R7 update")
    return components, complete, code, errors


def expected_evidence(directory):
    directory = Path(directory)
    errors = []
    expected = {}
    for key, env in BINDINGS:
        value = os.environ.get(env, "")
        if not value:
            errors.append(f"R7 update evidence context missing {env}")
        expected[key] = value
    try:
        host = (directory / "host").read_text().strip()
    except OSError:
        host = ""
        errors.append("R7 update evidence context missing host")
    expected["host"] = host
    try:
        compiler = (directory / "tonic.sha256").read_text().strip()
    except OSError:
        compiler = ""
        errors.append("R7 update evidence context missing compiler")
    expected["compiler"] = compiler
    if expected["sha"] and not COMMIT.fullmatch(expected["sha"]):
        errors.append("R7 update evidence context invalid GITHUB_SHA")
    if compiler and not SHA.fullmatch(compiler):
        errors.append("R7 update evidence context invalid compiler")
    return expected, errors


def validate_evidence(directory, expected):
    path = Path(directory) / "update.json"
    errors = []
    if not path.is_file():
        return ["R7 update evidence missing"]
    try:
        evidence = json.loads(path.read_text())
    except (OSError, ValueError):
        return ["R7 update evidence malformed"]
    if not isinstance(evidence, dict):
        return ["R7 update evidence malformed"]
    for key in expected:
        value = evidence.get(key)
        if not isinstance(value, str) or not value:
            errors.append(f"R7 update evidence malformed {key}")
        elif value != expected[key]:
            errors.append(f"R7 update evidence {key} mismatch")
    return errors


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--bind", action="store_true")
    group.add_argument("--evidence", action="store_true")
    args = parser.parse_args(argv)
    components, complete, code, errors = validate_logs(args.directory)
    if args.bind:
        expected, context = expected_evidence(args.directory)
        errors = errors + context
        if not errors:
            (args.directory / "update.json").write_text(
                json.dumps(expected, indent=2, sort_keys=True) + "\n")
    elif args.evidence:
        expected, context = expected_evidence(args.directory)
        errors = errors + context + validate_evidence(args.directory, expected)
    for message in dict.fromkeys(errors):
        print(message, file=sys.stderr)
    return bool(errors)


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
