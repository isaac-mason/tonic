#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
    echo "usage: $0 <repo> <install-lib>" >&2
    exit 2
fi

repo=$(cd "$1" && pwd)
install_lib=$2
source_root=$repo/lib/libc/musl
destination_root=$install_lib/libc/musl
inputs=$repo/tools/pieces/musl.inputs

mkdir -p "$destination_root"
while IFS= read -r entry || [ -n "$entry" ]; do
    [ -n "$entry" ] || continue
    case $entry in
    \#*|/*|*..*)
        echo "stage-pieces: invalid entry '$entry'" >&2
        exit 1
        ;;
    esac
    source=$source_root/$entry
    destination=$destination_root/$entry
    if [ ! -e "$source" ]; then
        echo "stage-pieces: missing '$source'" >&2
        exit 1
    fi
    mkdir -p "$(dirname "$destination")"
    if [ -d "$source" ]; then
        rm -rf "$destination"
        mkdir -p "$destination"
        cp -R "$source/." "$destination/"
    else
        cp "$source" "$destination"
    fi
done < "$inputs"
