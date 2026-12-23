#!/bin/sh
set -eu

tonic=$1
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
. "$here/../pins"
host=${2:-$host_arch-$host_os}
arch=${host%%-*}
os=${host#*-}
case $arch in
aarch64) arch='(aarch64|arm64)' ;;
esac
case $os in
macos) os=darwin ;;
esac

version=$("$tonic" --version)
printf '%s\n' "$version"
test "$version" = "$("$tonic" cc --version)"
test "$version" = "$("$tonic" c++ --version)"
printf '%s\n' "$version" | grep -Fq "clang version ${llvm_tag#llvmorg-}"
printf '%s\n' "$version" | grep -Eq "^Target: $arch-[^-]+-$os"
if [ "$os" = linux ]; then
    printf '%s\n' "$version" | grep -Fqx "Target: $("$tonic" cc -dumpmachine)"
    python3 -B "$here/machine-files.py" "$tonic"
    python3 -B "$here/startup.py" "$tonic" "$("$tonic" cc -dumpmachine | sed 's/-unknown//')"
fi
printf '%s\n' "$version" | grep -q '^Thread model: .'
printf '%s\n' "$version" | grep -q '^InstalledDir: .'
"$tonic" cc -target x86_64-linux-musl --version | grep -q '^Target: x86_64-unknown-linux-musl'
"$tonic" c++ -target aarch64-windows-gnu --version | grep -q '^Target: aarch64-unknown-windows-gnu'

if [ "${3:-}" = stage2 ] && [ "$os" = linux ]; then
    # mimalloc readme.md:498 and src/heap/process.c:830.
    startup=$(MIMALLOC_VERBOSE=1 "$tonic" --version 2>&1 >/dev/null)
    printf '%s\n' "$startup" | grep -q '^mimalloc: process init:' || {
        echo 'missing mimalloc in the Linux release compiler' >&2
        exit 1
    }
fi
