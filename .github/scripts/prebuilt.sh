#!/usr/bin/env bash
set -euo pipefail

seed=
same_pins=
if [ "$1" = --seed ]; then
    seed=$2
    shift 2
elif [ "$1" = --same-pins ]; then
    same_pins=pins
    shift
fi
name=$1
directory=$2
shift 2
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

python3 -B - "$name" "$seed" "$same_pins" > "$scratch/found" <<'PY'
import base64, json, os, subprocess, sys

name, seed, same_pins = sys.argv[1:]
repository = os.environ["GITHUB_REPOSITORY"]


def api(path):
    return json.loads(subprocess.run(["gh", "api", f"repos/{repository}/{path}"], check=True,
                                     stdout=subprocess.PIPE, encoding="utf-8").stdout)


if seed:
    with open(seed, encoding="utf-8") as source:
        seed = json.load(source)
    digest = seed.get("artifacts", {}).get(name)
    if not digest:
        raise SystemExit(f"prebuilt: the seed has no {name}")
    for artifact in api(f"actions/runs/{seed['run_id']}/artifacts?name={name}&per_page=100")["artifacts"]:
        if artifact["name"] == name and artifact["digest"] == digest and not artifact["expired"]:
            print(artifact["id"], digest.removeprefix("sha256:"), seed["run_id"], seed["head_sha"])
            raise SystemExit
    raise SystemExit(f"prebuilt: stage 1 run {seed['run_id']} no longer holds {name} with {digest}")
artifacts = api(f"actions/artifacts?name={name}&per_page=100")["artifacts"]
for artifact in sorted(artifacts, key=lambda entry: entry["created_at"], reverse=True):
    producer = artifact["workflow_run"]
    if artifact["expired"] or producer["head_branch"] not in ("main", os.environ["GITHUB_REF_NAME"]) or \
            producer["head_repository_id"] != producer["repository_id"]:
        continue
    if api(f"actions/runs/{producer['id']}")["path"] != ".github/workflows/stage1.yml":
        continue
    if same_pins:
        with open(same_pins, "rb") as pins:
            if base64.b64decode(api(f"contents/pins?ref={producer['head_sha']}")["content"]) != pins.read():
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
if [ $# -gt 0 ]; then
    tar -tf "$scratch/$name.tar" > "$scratch/members"
    for member in "$@"; do
        if ! grep -Fxq -- "$member" "$scratch/members"; then
            echo "prebuilt: $name from run $run has no $member" >&2
            exit 3
        fi
    done
fi
(cd "$directory" && tar -xf "$scratch/$name.tar" "$@")
echo "$name from stage 1 run $run at $revision"
