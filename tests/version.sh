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
printf '%s\n' "$version" | grep -q '^Thread model: .'
printf '%s\n' "$version" | grep -q '^InstalledDir: .'
"$tonic" cc -target x86_64-linux-musl --version | grep -q '^Target: x86_64-unknown-linux-musl'
"$tonic" c++ -target aarch64-windows-gnu --version | grep -q '^Target: aarch64-unknown-windows-gnu'
