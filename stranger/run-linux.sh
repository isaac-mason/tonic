#!/bin/bash
# usage: run-linux.sh <folder of downloaded outputs> <output folder>
set -u
arch=$(uname -m); from=$(cd "$1" && pwd); mkdir -p "$2"; o=$(cd "$2" && pwd)
for d in "$from"/*/targets/out "$from"/*/cmake/out "$from"/*/cmake-odd/out; do [ -d "$d" ] && mkdir -p "${d%/*/out}/out" && cp -R "$d/." "${d%/*/out}/out/"; done
try() { printf '%s | ' "$1" >> "$o/runs.txt"; shift; "$@" > "$o/last" 2>&1; c=$?; printf 'exit %s | %s\n' "$c" "$(head -c 300 "$o/last" | tr '\n' ' ')" >> "$o/runs.txt"; }
for image in ubuntu:20.04 debian:11 debian:10 centos:7 alpine:3.20; do docker pull -q $image; done
for host in "$from"/*/; do
    h=$(basename "$host"); chmod -R +x "$host"
    for p in "$host"out/$arch-linux-musl/*; do
        try "$h $arch-linux-musl $(basename "$p") on runner" "$p"
        try "$h $arch-linux-musl $(basename "$p") on alpine:3.20" docker run --rm --network none -v "$host:/x:ro" alpine:3.20 "/x/${p#"$host"}"
        try "$h $arch-linux-musl $(basename "$p") on centos:7" docker run --rm --network none -v "$host:/x:ro" centos:7 "/x/${p#"$host"}"
    done
    for p in "$host"out/$arch-linux-gnu*/*; do
        for image in ubuntu:20.04 debian:11 debian:10 centos:7; do
            try "$h $(basename "$(dirname "$p")") $(basename "$p") on $image" docker run --rm --network none -v "$host:/x:ro" $image "/x/${p#"$host"}"
        done
    done
    for abi in musl gnu; do
        p=${host}out/cmake/$arch-linux-$abi/bin/demo
        [ -f "$p" ] || { echo "$h cmake $abi: no program" >> "$o/runs.txt"; continue; }
        if [ $abi = gnu ]; then try "$h cmake $abi" "$p"; else try "$h cmake $abi on alpine" docker run --rm -v "$host:/x:ro" alpine:3.20 "/x/${p#"$host"}"; fi
    done
    for bits in 32 64; do
        w=${host}out/wasm$bits-freestanding/add.wasm
        try "$h wasm$bits" node -e "WebAssembly.instantiate(require('fs').readFileSync('$w')).then(m=>{const r=m.instance.exports.add(20,22);console.log(r);process.exit(r===42?0:1)}).catch(e=>{console.log(String(e));process.exit(3)})"
    done
done
rm -f "$o/last"; node --version >> "$o/runs.txt"
cat "$from"/*/digests.txt | sort -k2 | awk '{n[$2" "$1]++} END{for(k in n) print k, n[k]}' | sort > "$o/digests.txt"
cat "$o/runs.txt" "$o/digests.txt"
