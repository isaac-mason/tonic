#!/usr/bin/env bash
set -euo pipefail

case $(uname -s) in
Linux) sudo apt-get install -y autoconf automake libtool meson ninja-build ;;
Darwin)
    for tool in autoconf automake glibtool ninja go; do
        formula=$tool
        if [ "$tool" = glibtool ]; then formula=libtool; fi
        command -v "$tool" > /dev/null || brew install "$formula"
    done
    python3 -m pip install --break-system-packages meson
    ;;
*)
    python -m pip install meson
    /c/msys64/usr/bin/bash.exe -lc 'pacman -Sy --noconfirm --needed autotools'
    ;;
esac
rustup target add x86_64-unknown-linux-musl aarch64-unknown-linux-musl x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu \
    x86_64-apple-darwin aarch64-apple-darwin x86_64-pc-windows-gnu aarch64-pc-windows-gnullvm
