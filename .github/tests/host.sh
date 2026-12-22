#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/bin"
cat > "$work/bin/uname" <<'EOF'
#!/bin/sh
case $1 in
-s) echo "$FAKE_SYSTEM" ;;
-m) echo "$FAKE_MACHINE" ;;
esac
EOF
chmod +x "$work/bin/uname"

detect() {
    env -i PATH="$work/bin:$PATH" "$@" sh -c '. "$0/tests/host.sh"; echo "$host_arch-$host_os"' "$root"
}
expect() {
    local wanted=$1 found
    shift
    found=$(detect "$@")
    [ "$found" = "$wanted" ] || { echo "FAIL: $* is $found, not $wanted" >&2; exit 1; }
    echo "ok: $* is $wanted"
}

expect aarch64-windows FAKE_SYSTEM=MINGW64_NT-10.0-26200-ARM64 FAKE_MACHINE=x86_64
expect aarch64-windows FAKE_SYSTEM=MSYS_NT-10.0-26200-ARM64 FAKE_MACHINE=x86_64 PROCESSOR_ARCHITECTURE=AMD64
expect aarch64-windows FAKE_SYSTEM=MINGW64_NT-10.0-26200 FAKE_MACHINE=x86_64 RUNNER_ARCH=ARM64 PROCESSOR_ARCHITECTURE=AMD64
expect x86_64-windows FAKE_SYSTEM=MINGW64_NT-10.0-26100 FAKE_MACHINE=x86_64
expect x86_64-windows FAKE_SYSTEM=MINGW64_NT-10.0-26100 FAKE_MACHINE=x86_64 RUNNER_ARCH=X64
expect aarch64-macos FAKE_SYSTEM=Darwin FAKE_MACHINE=arm64
expect x86_64-linux FAKE_SYSTEM=Linux FAKE_MACHINE=x86_64

if detect FAKE_SYSTEM=MINGW64_NT-10.0-26100 FAKE_MACHINE=x86_64 sh -c '. "$0/tests/host.sh"; targets=aarch64-windows-gnu; TONIC_HOST=aarch64-windows; require_native "" autotools-static' "$root" 2> "$work/log"; then
    echo "FAIL: a test on another machine passed" >&2
    exit 1
fi
grep -Fxq 'host: detected x86_64-windows on aarch64-windows' "$work/log" || { cat "$work/log" >&2; exit 1; }
echo "ok: a test on another machine fails"
