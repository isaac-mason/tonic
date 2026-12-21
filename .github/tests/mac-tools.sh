#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
script=$root/.github/scripts/mac-tools.sh
work=$(cd "$(mktemp -d "${TMPDIR:-/tmp}/mac-tools-test.XXXXXX")" && pwd)
trap 'rm -rf "$work"' EXIT

tools="llvm-rc llvm-ar llvm-ranlib llvm-tblgen clang-tblgen llvm-libtool-darwin"
. "$root/pins"

file_mode() {
    stat -f %Lp "$1" 2>/dev/null || stat -c %a "$1"
}

sha256_file() {
    if command -v sha256sum > /dev/null 2>&1; then
        sha256sum < "$1" | cut -d' ' -f1
    else
        shasum -a 256 < "$1" | cut -d' ' -f1
    fi
}

reject() {
    local label=$1
    shift
    if "$@" > "$work/reject.out" 2>&1; then
        echo "FAIL: $label was accepted" >&2
        cat "$work/reject.out" >&2
        exit 1
    fi
    echo "ok: $label rejected"
}

# Source-only checkout uses the real llvm_source helper against stubbed git and CMake.
native=$work/native
mkdir -p "$native/tests" "$native/tools" "$native/patches" "$native/bin"
cp "$root/tests/native-tools.sh" "$root/tests/host.sh" "$native/tests/"
cp "$root/pins" "$native/pins"
cp "$root/tools/llvm_source.sh" "$native/tools/"
cat > "$native/bin/git" <<'EOF'
#!/bin/sh
printf 'git %s\n' "$*" >> "$STUB_LOG"
if [ "${1:-}" = -C ]; then dir=$2; shift 2; fi
cmd=${1:-}
case $cmd in
    init)
        shift
        [ "${1:-}" = -q ] && shift
        mkdir -p "$1/.git"
        ;;
    sparse-checkout)
        shift
        case ${1:-} in
            init)
                mkdir -p "$dir/.git"
                : > "$dir/.git/sparse"
                ;;
            list)
                if [ -f "$dir/.git/sparse" ]; then cat "$dir/.git/sparse"; fi
                ;;
            set)
                shift
                : > "$dir/.git/sparse"
                for source in "$@"; do printf '%s\n' "$source" >> "$dir/.git/sparse"; done
                ;;
        esac
        ;;
    rev-parse)
        if [ -f "$dir/.git/head" ]; then cat "$dir/.git/head"; else exit 1; fi
        ;;
    checkout)
        printf '%s\n' "$STUB_COMMIT" > "$dir/.git/head"
        ;;
    remote | config | fetch | reset | apply) ;;
esac
EOF
cat > "$native/bin/cmake" <<'EOF'
#!/bin/sh
printf 'cmake %s\n' "$*" >> "$STUB_LOG"
exit 1
EOF
chmod +x "$native/bin/git" "$native/bin/cmake"

export STUB_LOG=$native/log
export STUB_COMMIT=$llvm_commit
if ! PATH="$native/bin:$PATH" sh "$native/tests/native-tools.sh" --source-only > "$native/out" 2>&1; then
    echo "FAIL: source-only checkout failed" >&2
    cat "$native/out" >&2
    exit 1
fi
grep -Fxq "git -C $native/llvm-project fetch --depth 1 --filter=blob:none origin tag $llvm_tag" "$STUB_LOG"
grep -Fxq "git -C $native/llvm-project checkout -q $llvm_tag" "$STUB_LOG"
[ "$(cat "$native/llvm-project/.git/head")" = "$llvm_commit" ]
if grep -q '^cmake' "$STUB_LOG"; then
    echo "FAIL: source-only ran CMake" >&2
    exit 1
fi
echo "ok: source-only checked out the pin without CMake"

rm -rf "$native/llvm-project"
: > "$STUB_LOG"
reject "source-only pin mismatch" env PATH="$native/bin:$PATH" STUB_COMMIT=0000000000000000000000000000000000000000 \
    sh "$native/tests/native-tools.sh" --source-only

# Mac helper fixtures.
export GITHUB_RUN_ID=1234567
export GITHUB_RUN_ATTEMPT=2
export GITHUB_SHA=0123456789abcdef0123456789abcdef01234567
export EXEC_LOG=$work/exec.log
mkdir -p "$work/stubs"
cat > "$work/stubs/lipo" <<'EOF'
#!/bin/sh
printf '%s\n' "${STUB_ARCH:-arm64}"
EOF
cat > "$work/stubs/file" <<'EOF'
#!/bin/sh
if [ -n "${STUB_FILE_KIND:-}" ]; then
    printf '%s\n' "$STUB_FILE_KIND"
else
    printf 'Mach-O 64-bit executable %s\n' "${STUB_ARCH:-arm64}"
fi
EOF
chmod +x "$work/stubs/lipo" "$work/stubs/file"
export PATH="$work/stubs:$PATH"

make_bin() {
    local dir=$1 name
    mkdir -p "$dir"
    for name in $tools; do
        printf '#!/bin/sh\necho %s >> "$EXEC_LOG"\nexit 97\n' "$name" > "$dir/$name"
        chmod 755 "$dir/$name"
    done
    rm "$dir/llvm-ranlib"
    ln -s llvm-ar "$dir/llvm-ranlib"
    chmod 750 "$dir/llvm-rc"
}

make_bin "$work/bin"
base_archive=$work/mac-tools.tar
base_manifest=$work/manifest.json
bash "$script" pack "$work/bin" "$base_archive" "$base_manifest"
[ -f "$base_archive" ] && [ -f "$base_manifest" ]
grep -Fq "\"run_id\": \"$GITHUB_RUN_ID\"" "$base_manifest"
grep -Fq "\"attempt\": \"$GITHUB_RUN_ATTEMPT\"" "$base_manifest"
grep -Fq "\"revision\": \"$GITHUB_SHA\"" "$base_manifest"
grep -Fq "\"llvm_tag\": \"$llvm_tag\"" "$base_manifest"
grep -Fq "\"llvm_commit\": \"$llvm_commit\"" "$base_manifest"
grep -Fq '  "architecture": "arm64",' "$base_manifest"

listed=$(tar -tf "$base_archive" | LC_ALL=C sort | tr '\n' ' ')
expected=$(printf '%s\n' $tools | LC_ALL=C sort | tr '\n' ' ')
[ "$listed" = "$expected" ]
echo "ok: pack writes the six helpers and manifest metadata"

for mapping in aarch64-macos x86_64-macos; do
    build=$work/build-$mapping
    bash "$script" verify-unpack "$base_archive" "$base_manifest" "$build" "$mapping"
    for name in $tools; do
        file=$build/stage1/llvm/bin/$name
        [ -f "$file" ] && [ ! -L "$file" ] && [ -x "$file" ]
    done
    cmp "$build/stage1/llvm/bin/llvm-ar" "$build/stage1/llvm/bin/llvm-ranlib"
    [ "$(file_mode "$build/stage1/llvm/bin/llvm-rc")" = 750 ]
    [ "$(file_mode "$build/stage1/llvm/bin/llvm-ar")" = 755 ]
    echo "ok: verify-unpack maps $mapping to the ARM helper archive"
done

make_bin "$work/bin-missing"
rm "$work/bin-missing/llvm-libtool-darwin"
reject "missing libtool helper" bash "$script" pack "$work/bin-missing" "$work/missing.tar" "$work/missing.json"

make_bin "$work/bin-noexec"
chmod 644 "$work/bin-noexec/llvm-libtool-darwin"
reject "non-executable helper mode" bash "$script" pack "$work/bin-noexec" "$work/noexec.tar" "$work/noexec.json"

sed 's/"llvm_commit": "[^"]*"/"llvm_commit": "0000000000000000000000000000000000000000"/' \
    "$base_manifest" > "$work/manifest-pin.json"
reject "wrong LLVM pin" bash "$script" verify-unpack "$base_archive" "$work/manifest-pin.json" "$work/build-pin" aarch64-macos

sed 's/"architecture": "arm64"/"architecture": "x86_64"/' \
    "$base_manifest" > "$work/manifest-arch.json"
reject "wrong manifest architecture" bash "$script" verify-unpack "$base_archive" "$work/manifest-arch.json" "$work/build-bad-arch" aarch64-macos

reject "wrong executable architecture" env STUB_ARCH=x86_64 \
    bash "$script" verify-unpack "$base_archive" "$base_manifest" "$work/build-x86" x86_64-macos

reject "wrong attempt" env GITHUB_RUN_ATTEMPT=3 \
    bash "$script" verify-unpack "$base_archive" "$base_manifest" "$work/build-attempt" aarch64-macos

reject "wrong run id" env GITHUB_RUN_ID=7654321 \
    bash "$script" verify-unpack "$base_archive" "$base_manifest" "$work/build-run" aarch64-macos

reject "wrong revision" env GITHUB_SHA=deadbeefdeadbeefdeadbeefdeadbeefdeadbeef \
    bash "$script" verify-unpack "$base_archive" "$base_manifest" "$work/build-revision" aarch64-macos

reject "unknown target mapping" \
    bash "$script" verify-unpack "$base_archive" "$base_manifest" "$work/build-target" aarch64-linux-musl

cp "$base_archive" "$work/tampered.tar"
printf 'x' >> "$work/tampered.tar"
reject "archive digest mismatch" bash "$script" verify-unpack "$work/tampered.tar" "$base_manifest" "$work/build-digest" aarch64-macos

head -c 200 "$base_archive" > "$work/damaged.tar"
damaged_sha=$(sha256_file "$work/damaged.tar")
sed "s/\"archive_sha256\": \"[^\"]*\"/\"archive_sha256\": \"$damaged_sha\"/" \
    "$base_manifest" > "$work/manifest-damaged.json"
reject "damaged tar" bash "$script" verify-unpack "$work/damaged.tar" "$work/manifest-damaged.json" "$work/build-damaged" aarch64-macos

if [ -e "$EXEC_LOG" ]; then
    echo "FAIL: a packaged helper was executed" >&2
    cat "$EXEC_LOG" >&2
    exit 1
fi
echo "ok: no packaged helper was executed"
echo "all mac-tools fixtures passed"
