#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
. "$root/tools/fetch.sh"

go_version=1.27.5
go_amd64_sha256=830cfc7aa9cac957f03908131bee2a0e0e5d5b22f1596e2b5dcdd8740e1ee597
go_arm64_sha256=fc3e42ad253316ca380b8c79650e5949a2070035240bcba14020400eef19d2b0

install_go() {
    local architecture sha256
    case $(uname -m) in
    x86_64) architecture=amd64 sha256=$go_amd64_sha256 ;;
    arm64) architecture=arm64 sha256=$go_arm64_sha256 ;;
    esac
    fetch_archive "go$go_version.darwin-$architecture.tar.gz" "$sha256" "https://go.dev/dl/go$go_version.darwin-$architecture.tar.gz"
    tar -xzf "$archive" -C "$(dirname "$archive")"
    ln -sf "$(dirname "$archive")/go/bin/go" "$(brew --prefix)/bin/go"
}

case $(uname -s) in
Linux) sudo apt-get install -y autoconf automake libtool meson ninja-build ;;
Darwin)
    for tool in autoconf automake glibtool ninja; do
        formula=$tool
        if [ "$tool" = glibtool ]; then formula=libtool; fi
        command -v "$tool" > /dev/null || brew install "$formula"
    done
    command -v go > /dev/null || install_go
    python3 -m pip install --break-system-packages meson
    ;;
*)
    python -m pip install meson
    /c/msys64/usr/bin/bash.exe -lc 'pacman -Sy --noconfirm --needed autotools'
    ;;
esac
rustup target add x86_64-unknown-linux-musl aarch64-unknown-linux-musl x86_64-unknown-linux-gnu aarch64-unknown-linux-gnu \
    x86_64-apple-darwin aarch64-apple-darwin x86_64-pc-windows-gnu aarch64-pc-windows-gnullvm
