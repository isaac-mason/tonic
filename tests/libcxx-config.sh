#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

cat > config.cpp <<'EOS'
#include <filesystem>
#include <thread>
#include <vector>
int main() { return 0; }
EOS

status=0
for arch in x86_64 aarch64; do
    for target in "$arch-linux-musl" "$arch-linux-gnu" "$arch-macos" "$arch-windows-gnu"; do
        "$tonic" c++ -target "$target" -std=c++23 -fsyntax-only -Wsystem-headers -Wundef config.cpp 2> log || {
            head -n 5 log >&2
            status=1
        }
        if grep "'_LIBCPP_[A-Z0-9_]*' is not defined" log > undefined; then
            echo "libcxx-config: $target: __config_site leaves settings out: $(sed "s/.*'\(_LIBCPP_[A-Z0-9_]*\)'.*/\1/" undefined | sort -u | tr '\n' ' ')" >&2
            status=1
        fi
    done
done
[ "$status" = 0 ] || exit 1
echo "libcxx-config: PASS"
