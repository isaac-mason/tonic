#!/bin/sh
set -eu

if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "usage: $0 <repo> <install-lib> [<llvm-source>]" >&2
    exit 2
fi

repo=$(cd "$1" && pwd)
install_lib=$2
llvm_source=
if [ "$#" -eq 3 ]; then
    llvm_source=$(cd "$3" && pwd)
fi

for inputs in "$repo"/tools/pieces/*.inputs; do
    [ -e "$inputs" ] || continue
    while IFS= read -r entry || [ -n "$entry" ]; do
        case $entry in
        ""|\#*)
            echo "stage-pieces: invalid entry '$entry' in $inputs" >&2
            exit 1
            ;;
        esac
        set -- $entry
        if [ "$#" -ne 2 ]; then
            echo "stage-pieces: invalid entry '$entry' in $inputs" >&2
            exit 1
        fi
        source=$1
        destination=$2
        case $source in
        llvm:*)
            llvm_path=${source#llvm:}
            if [ -z "$llvm_path" ] || [ -z "$llvm_source" ]; then
                echo "stage-pieces: invalid entry '$entry' in $inputs" >&2
                exit 1
            fi
            case $llvm_path in
            /*|*..*)
                echo "stage-pieces: invalid entry '$entry' in $inputs" >&2
                exit 1
                ;;
            esac
            source=$llvm_source/$llvm_path
            ;;
        ""|/*|*..*)
            echo "stage-pieces: invalid entry '$entry' in $inputs" >&2
            exit 1
            ;;
        *)
            source=$repo/$source
            ;;
        esac
        case $destination in
        ""|/*|*..*)
            echo "stage-pieces: invalid entry '$entry' in $inputs" >&2
            exit 1
            ;;
        esac
        destination=$install_lib/$destination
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
done
