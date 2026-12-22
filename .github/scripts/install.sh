#!/usr/bin/env bash
set -euo pipefail

tonic=$1
if [ "$RUNNER_OS" = Windows ]; then
    directory=/d/opt/tonic
    mkdir -p /d/opt
    mkdir "$directory"
else
    directory=/opt/tonic
    sudo mkdir "$directory"
    sudo chown "$(id -u):$(id -g)" "$directory"
fi
cp -R "$(dirname "$tonic")/." "$directory/"
echo "tonic=$directory/$(basename "$tonic")" >> "$GITHUB_OUTPUT"
