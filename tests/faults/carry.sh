#!/bin/sh
set -eu

if [ "$#" -lt 2 ]; then
    echo "usage: tests/faults/carry.sh SOURCE PATCH..." >&2
    exit 2
fi
source=$(cd "$1" && pwd)
shift
staged=$(sh "$source/tools/stage-install.sh" --list "$source")
windows_only="src/linker_wrapper.c src/windows_strdup.cpp"

is_staged() {
    for input in $staged; do
        case $1 in "$input" | "$input"/*) return 0 ;; esac
    done
    return 1
}

status=0
for patch in "$@"; do
    files=$(tr -d '\r' < "$patch" | sed -n -E 's#^diff --git a/(.*) b/(.*)$#\1 \2#p' | tr ' ' '\n' | sort -u)
    if [ -z "$files" ]; then
        echo "carry: $patch names no file" >&2
        status=1
        continue
    fi
    ways=
    for file in $files; do
        way=
        case $file in
        src/* | tests/* | CMakeLists.txt | cmake/PieceIdentity.cmake | cmake/linker-names.txt | cmake/tonic.cmake) way=build ;;
        esac
        case ${FAULT_HOST:-} in
        *windows*) ;;
        *) case " $windows_only " in *" $file "*) way= ;; esac ;;
        esac
        if is_staged "$file"; then way=stage; fi
        if [ -z "$way" ]; then
            echo "carry: ${patch##*/} changes $file, and tests/faults/run.sh does not know how that reaches the installed copy" >&2
            status=1
        fi
        ways="$ways $way"
    done
    case "$ways " in *" stage "*) way=stage ;; *) way=build ;; esac
    if [ "$status" = 0 ]; then printf '%s %s\n' "$(basename "$patch" .patch)" "$way"; fi
done
exit "$status"
