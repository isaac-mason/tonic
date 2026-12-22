#!/usr/bin/env bash
set -euo pipefail

case $(uname -s) in
Linux) sudo apt-get install -y autoconf automake libtool meson ninja-build ;;
Darwin) brew install autoconf automake libtool meson ninja ;;
*) python -m pip install meson ;;
esac
rustup target add x86_64-unknown-linux-musl aarch64-unknown-linux-musl x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu \
    x86_64-apple-darwin aarch64-apple-darwin x86_64-pc-windows-gnu aarch64-pc-windows-gnullvm
