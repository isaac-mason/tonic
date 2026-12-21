#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
. "$root/pins"

tools="llvm-rc llvm-ar llvm-ranlib llvm-tblgen clang-tblgen llvm-libtool-darwin"
helper_arch=arm64

usage() {
    echo "usage: .github/scripts/mac-tools.sh pack <bin-dir> <archive> <manifest>" >&2
    echo "       .github/scripts/mac-tools.sh verify-unpack <archive> <manifest> <build-dir> [target]" >&2
    exit 2
}

fail() {
    echo "mac-tools: $*" >&2
    exit 1
}

sha256_file() {
    if command -v sha256sum > /dev/null 2>&1; then
        sha256sum < "$1" | cut -d' ' -f1
    else
        shasum -a 256 < "$1" | cut -d' ' -f1
    fi
}

require_env() {
    if [ -z "$(eval "printf '%s' \"\${$1:-}\"")" ]; then
        fail "$1 is required"
    fi
}

target_arch() {
    case $1 in
        aarch64-macos | x86_64-macos) echo "$helper_arch" ;;
        *) fail "unsupported Mac target: $1" ;;
    esac
}

temp_dir=
cleanup() {
    if [ -n "$temp_dir" ]; then
        rm -rf "$temp_dir"
    fi
}
trap cleanup EXIT

check_manifest() {
    local manifest=$1 expected=$2 archive_digest=$3
    python3 - "$manifest" "$expected" "$GITHUB_RUN_ID" "$GITHUB_RUN_ATTEMPT" \
        "$GITHUB_SHA" "$llvm_tag" "$llvm_commit" "$archive_digest" <<'PY'
import json
import sys

manifest_path, expected, run_id, attempt, revision, tag, commit, archive_digest = sys.argv[1:9]
try:
    with open(manifest_path, encoding="utf-8") as source:
        data = json.load(source)
except Exception as error:
    print(f"mac-tools: invalid manifest: {error}", file=sys.stderr)
    sys.exit(1)

names = [
    "llvm-rc",
    "llvm-ar",
    "llvm-ranlib",
    "llvm-tblgen",
    "clang-tblgen",
    "llvm-libtool-darwin",
]
fields = {
    "archive_sha256",
    "architecture",
    "attempt",
    "files",
    "llvm_commit",
    "llvm_tag",
    "revision",
    "run_id",
}
if not isinstance(data, dict) or set(data) != fields:
    print("mac-tools: manifest has missing or unexpected fields", file=sys.stderr)
    sys.exit(1)
for key in fields - {"files"}:
    if not isinstance(data[key], str) or not data[key]:
        print(f"mac-tools: manifest {key} must be a nonempty string", file=sys.stderr)
        sys.exit(1)
files = data["files"]
if not isinstance(files, dict) or set(files) != set(names):
    print("mac-tools: manifest files must list exactly the six helper tools", file=sys.stderr)
    sys.exit(1)
for name in names:
    value = files[name]
    if (
        not isinstance(value, str)
        or len(value) != 64
        or any(character not in "0123456789abcdef" for character in value)
    ):
        print(f"mac-tools: manifest digest for {name} is invalid", file=sys.stderr)
        sys.exit(1)
if len(data["archive_sha256"]) != 64 or any(
    character not in "0123456789abcdef" for character in data["archive_sha256"]
):
    print("mac-tools: manifest archive_sha256 is invalid", file=sys.stderr)
    sys.exit(1)

expected_values = [
    ("run_id", run_id),
    ("attempt", attempt),
    ("revision", revision),
    ("llvm_tag", tag),
    ("llvm_commit", commit),
    ("architecture", expected),
    ("archive_sha256", archive_digest),
]
for key, want in expected_values:
    if data[key] != want:
        print(
            f"mac-tools: manifest {key} {data[key]!r} does not match expected {want!r}",
            file=sys.stderr,
        )
        sys.exit(1)

print(data["archive_sha256"])
for name in names:
    print(files[name])
PY
}

pack() {
    if [ $# -ne 3 ]; then
        usage
    fi
    local bin=$1 archive=$2 manifest=$3
    require_env GITHUB_RUN_ID
    require_env GITHUB_RUN_ATTEMPT
    require_env GITHUB_SHA
    case $(uname -m) in
        arm64 | aarch64) ;;
        *) fail "Mac helper tools require an ARM host" ;;
    esac
    [ -d "$bin" ] || fail "missing helper directory $bin"

    local stage name src
    stage=$(mktemp -d "${TMPDIR:-/tmp}/mac-tools.XXXXXX")
    temp_dir=$stage
    for name in $tools; do
        src=$bin/$name
        [ -f "$src" ] || fail "missing $name in $bin"
        [ -x "$src" ] || fail "$name in $bin is not executable"
        cp -pL "$src" "$stage/$name"
        [ -f "$stage/$name" ] && [ ! -L "$stage/$name" ] || fail "could not materialize $name"
        [ -x "$stage/$name" ] || fail "materialized $name is not executable"
    done

    mkdir -p "$(dirname "$archive")" "$(dirname "$manifest")"
    COPYFILE_DISABLE=1 tar -cf "$archive" -C "$stage" $tools

    local index=0 separator
    {
        printf '{\n'
        printf '  "run_id": "%s",\n' "$GITHUB_RUN_ID"
        printf '  "attempt": "%s",\n' "$GITHUB_RUN_ATTEMPT"
        printf '  "revision": "%s",\n' "$GITHUB_SHA"
        printf '  "llvm_tag": "%s",\n' "$llvm_tag"
        printf '  "llvm_commit": "%s",\n' "$llvm_commit"
        printf '  "architecture": "%s",\n' "$helper_arch"
        printf '  "archive_sha256": "%s",\n' "$(sha256_file "$archive")"
        printf '  "files": {\n'
        for name in $tools; do
            index=$((index + 1))
            separator=,
            if [ "$index" -eq 6 ]; then
                separator=
            fi
            printf '    "%s": "%s"%s\n' "$name" "$(sha256_file "$stage/$name")" "$separator"
        done
        printf '  }\n'
        printf '}\n'
    } > "$manifest"
}

verify_unpack() {
    if [ $# -ne 3 ] && [ $# -ne 4 ]; then
        usage
    fi
    local archive=$1 manifest=$2 build=$3 expected
    if [ $# -eq 4 ]; then
        expected=$(target_arch "$4")
    else
        expected=$helper_arch
    fi
    require_env GITHUB_RUN_ID
    require_env GITHUB_RUN_ATTEMPT
    require_env GITHUB_SHA
    [ -f "$archive" ] || fail "missing archive $archive"
    [ -f "$manifest" ] || fail "missing manifest $manifest"

    local archive_digest digests
    archive_digest=$(sha256_file "$archive")
    if ! digests=$(check_manifest "$manifest" "$expected" "$archive_digest"); then
        exit 1
    fi
    set -- $digests
    local archive_sha=$1
    shift
    [ "$archive_sha" = "$archive_digest" ] || fail "archive digest mismatch"

    local listed expected_listed actual_listed
    if ! listed=$(tar -tf "$archive" 2>/dev/null); then
        fail "archive is damaged"
    fi
    expected_listed=$(printf '%s\n' $tools | LC_ALL=C sort | tr '\n' ' ')
    actual_listed=$(printf '%s\n' "$listed" | LC_ALL=C sort | tr '\n' ' ')
    [ "$actual_listed" = "$expected_listed" ] || fail "archive entries do not match the six helper tools"

    mkdir -p "$build"
    local stage name want file archs arch kind seen
    stage=$(mktemp -d "$build/.mac-tools.XXXXXX")
    temp_dir=$stage
    if ! tar -xf "$archive" -C "$stage"; then
        fail "archive extraction failed"
    fi
    for name in $tools; do
        want=$1
        shift
        file=$stage/$name
        [ -f "$file" ] && [ ! -L "$file" ] || fail "$name is missing or not a regular file"
        [ -x "$file" ] || fail "$name is not executable"
        [ "$(sha256_file "$file")" = "$want" ] || fail "$name digest mismatch"
        if ! archs=$(lipo -archs "$file" 2>/dev/null); then
            fail "lipo could not read $name"
        fi
        seen=0
        for arch in $archs; do
            [ "$arch" = "$expected" ] || fail "$name has architecture $arch, expected $expected"
            seen=1
        done
        [ "$seen" = 1 ] || fail "$name has no architecture"
        if ! kind=$(file -b "$file" 2>/dev/null); then
            fail "file could not read $name"
        fi
        case $kind in
            *Mach-O*executable*) ;;
            *) fail "$name is not a Mach-O executable" ;;
        esac
        case $kind in
            *"$expected"*) ;;
            *) fail "$name executable architecture is not $expected" ;;
        esac
    done

    local bin_dir
    bin_dir=$build/stage1/llvm/bin
    mkdir -p "$bin_dir"
    for name in $tools; do
        mv -f "$stage/$name" "$bin_dir/$name"
    done
    rmdir "$stage" 2>/dev/null || true
    temp_dir=
}

if [ $# -lt 1 ]; then
    usage
fi
command=$1
shift
case $command in
    pack) pack "$@" ;;
    verify-unpack) verify_unpack "$@" ;;
    *) usage ;;
esac
