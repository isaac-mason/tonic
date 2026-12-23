#!/usr/bin/env bash
arch=${2%%-*}
case $1-$2 in
rust-*-macos) echo "$arch-apple-darwin" ;;
rust-aarch64-windows-gnu) echo aarch64-pc-windows-gnullvm ;;
rust-x86_64-windows-gnu) echo x86_64-pc-windows-gnu ;;
rust-*) echo "$arch-unknown-linux-${2##*-}" ;;
gnu-*-macos) echo "$arch-apple-darwin24" ;;
gnu-*-windows-gnu) echo "$arch-w64-mingw32" ;;
gnu-*) echo "$arch-unknown-linux-${2##*-}" ;;
esac
