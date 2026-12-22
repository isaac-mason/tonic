#!/bin/sh
set -eu

list_mode=0
if [ "${1:-}" = "--list" ]; then
    if [ "$#" -eq 1 ]; then
        repo=$(cd -P "$(dirname "$0")/.." && pwd)
    elif [ "$#" -eq 2 ]; then
        repo=$(cd -P "$2" && pwd)
    else
        echo "usage: $0 --list [<repo>] | $0 <repo> <install-lib> [<llvm-source>]" >&2
        exit 2
    fi
    list_mode=1
    install_lib=
    llvm_source=
else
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
    if [ -n "$llvm_source" ]; then
        sh "$0" --list "$repo" > /dev/null
        . "$repo/pins"
        . "$repo/tools/llvm_source.sh"
        llvm_paths=$(awk '$1 ~ /^llvm:/ { sub(/^llvm:/, "", $1); gsub(/\+/, " ", $1); print $1 }' "$repo"/tools/pieces/*.inputs)
        llvm_paths_unmodified "$llvm_source" "$llvm_commit" "$repo/llvm-project/.git" "$llvm_paths"
    fi
fi
destinations=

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
            if [ -z "$llvm_path" ] || { [ -z "$llvm_source" ] && [ "$list_mode" != 1 ]; }; then
                echo "stage-pieces: invalid entry '$entry' in $inputs" >&2
                exit 1
            fi
            case $llvm_path in
            /*|*..*)
                echo "stage-pieces: invalid entry '$entry' in $inputs" >&2
                exit 1
                ;;
            esac
            if [ "$list_mode" = 1 ]; then
                source=$llvm_path
            else
                source=$llvm_source/$llvm_path
            fi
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
        if [ "$list_mode" = 1 ]; then
            destinations="$destinations$destination
"
            continue
        fi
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
if [ "$list_mode" = 1 ]; then
    printf '%s' "$destinations" | sort -u
fi
