#!/bin/bash
# usage: linux.sh <package folder> <output folder>; needs docker
set -u
s=$(cd "$(dirname "$0")" && pwd); dl=$(cd "$1" && pwd); mkdir -p "$2"; o=$(cd "$2" && pwd)
arch=$(uname -m)
tree=$RUNNER_TEMP/tree; mkdir -p "$tree"; tar -C "$tree" -xf "$dl"/*.tar.xz
name=$(ls "$tree")
ls -la "$tree/$name" > "$o/listing.txt"; (cd "$tree" && find . | wc -l; du -sh .) >> "$o/listing.txt"
odd=$RUNNER_TEMP/"my tools é 空"; mkdir -p "$odd"; cp -a "$tree/$name" "$odd/$name"
newer=$RUNNER_TEMP/newer; cp -a "$tree/$name" "$newer"; cp "$s/../cmake/tonic.cmake" "$newer/cmake/tonic.cmake"
box() {
    local dir=$1 image=$2 part=$3; shift 3
    mkdir -p "$o/$dir"; chmod 777 "$o/$dir"
    docker run --rm --network none -v "$s:/s:ro" -v "$dl:/dl:ro" -v "$tree/$name:/t:ro" -v "$odd:/opt/my tools é 空:ro" -v "$newer:/newer:ro" \
        -v "$o/$dir:/o" -e IMAGE="$image" "$@" "$image" sh /s/box.sh "$part" || echo "box $dir: docker exit $?" | tee -a "$o/$dir/table.txt"
}
printf 'FROM ubuntu:24.04\nRUN apt-get update && apt-get install -y --no-install-recommends cmake ninja-build\n' | docker build -q -t withcmake - 
docker pull -q ubuntu:24.04
for image in ubuntu:24.04 debian:12-slim alpine:3.20 fedora:41; do box "first-${image%%:*}" $image first; done
pair() { while [ "$(jobs -rp | wc -l)" -ge 2 ]; do wait -n; done; "$@" & }
odd_tree="/opt/my tools é 空/$name"
pair box targets ubuntu:24.04 targets
pair box readme ubuntu:24.04 readme
pair box place-root ubuntu:24.04 place -e PLACE="$odd_tree"
pair box place-user ubuntu:24.04 place -e PLACE="$odd_tree" --user 1234:1234
pair box place-alpine alpine:3.20 place -e PLACE="$odd_tree" --user 1234:1234 -e HOME=/tmp
pair box race ubuntu:24.04 race
pair box wrong ubuntu:24.04 wrong --tmpfs /small:size=12m --tmpfs /tiny:size=64k --tmpfs /noexec:noexec,size=900m
pair box user ubuntu:24.04 user --user 1234:1234
pair box cmake withcmake cmake -e TREE=/t
pair box cmake-odd withcmake cmake -e TREE="$odd_tree"
pair box cmake-main withcmake cmake -e TREE=/newer
for image in ubuntu:14.04 centos:7 centos:6 debian:8 alpine:3.3 debian:10 debian:11; do pair box "old-${image/:/-}" $image old; done
pair box small-memory ubuntu:24.04 old --memory 1g --memory-swap 1g
wait
sudo chown -R "$(id -u)" "$o"
for f in "$o"/*/table.txt; do echo "--- ${f%/table.txt}"; cat "$f"; done
