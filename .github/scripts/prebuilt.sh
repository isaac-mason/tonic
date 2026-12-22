#!/usr/bin/env bash
set -euo pipefail

name=$1
directory=$2
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

python3 -B - "$name" > "$scratch/found" <<'PY'
import json, os, subprocess, sys

name = sys.argv[1]
repository = os.environ["GITHUB_REPOSITORY"]


def api(path):
    return json.loads(subprocess.run(["gh", "api", f"repos/{repository}/{path}"], check=True,
                                     stdout=subprocess.PIPE, encoding="utf-8").stdout)


artifacts = api(f"actions/artifacts?name={name}&per_page=100")["artifacts"]
for artifact in sorted(artifacts, key=lambda entry: entry["created_at"], reverse=True):
    producer = artifact["workflow_run"]
    if artifact["expired"] or producer["head_branch"] not in ("main", os.environ["GITHUB_REF_NAME"]) or \
            producer["head_repository_id"] != producer["repository_id"]:
        continue
    if api(f"actions/runs/{producer['id']}")["path"] != ".github/workflows/stage1.yml":
        continue
    print(artifact["id"], artifact["digest"].removeprefix("sha256:"), producer["id"], producer["head_sha"])
    break
else:
    raise SystemExit(f"prebuilt: no stage 1 run on main or this branch holds {name}; dispatch stage1")
PY
read -r id digest run revision < "$scratch/found"
gh api "repos/$GITHUB_REPOSITORY/actions/artifacts/$id/zip" > "$scratch/artifact.zip"
if command -v sha256sum > /dev/null 2>&1; then
    actual=$(sha256sum < "$scratch/artifact.zip" | cut -d' ' -f1)
else
    actual=$(shasum -a 256 < "$scratch/artifact.zip" | cut -d' ' -f1)
fi
if [ "$actual" != "$digest" ]; then
    echo "prebuilt: $name from run $run is $actual, recorded $digest" >&2
    exit 1
fi
(cd "$scratch" && cmake -E tar xf artifact.zip && rm artifact.zip)
rm -rf "$directory"
mkdir -p "$directory"
tar -xf "$scratch/$name.tar" -C "$directory"
echo "$name from stage 1 run $run at $revision"
