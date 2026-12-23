#!/bin/bash
# usage: fixed.sh <folder of the fixed tonic>; the failing cases again, and a range of glibc versions
set -u
s=$(cd "$(dirname "$0")" && pwd); tree=$(cd "$1" && pwd); arch=$(uname -m); w=$(mktemp -d); cd "$w"; cp "$s"/src/* .
sed 's/^int main() {/thread_local std::string kept = "kept";\nint main() { if (kept.empty()) return 9;/' app.cpp > old.cpp
export TONIC_GLOBAL_CACHE_DIR=$w/cache
versions="2.17 2.18 2.26 2.27 2.31 2.35 2.44"; [ "$arch" = x86_64 ] && versions="2.2.5 2.5 2.12 2.15 2.16 $versions"
for v in $versions; do
    "$tree/tonic" c++ -target "$arch-linux-gnu.$v" old.cpp -o "g-$v" 2> log; c=$?
    echo "link for glibc $v: exit $c $(grep -m3 'error' log | tr '\n' ' ')"
done
for image in centos:7 ubuntu:14.04 debian:10 debian:11 ubuntu:24.04; do
    docker run --rm --network none -v "$tree:/t:ro" -v "$w:/w:ro" $image sh -c "cd /tmp && cp /w/old.cpp . && /t/tonic c++ old.cpp -o a 2>log; e=\$?; grep error: log; echo native link \$e; ./a; echo run \$?; for v in $versions; do [ -f /w/g-\$v ] && { /w/g-\$v > o 2>&1; echo \"built for \$v: exit \$? \$(head -c 150 o)\"; }; done" 2>&1 | sed "s/^/$image: /"
done
