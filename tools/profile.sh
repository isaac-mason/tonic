#!/bin/sh
# A release build must use the same merged IR profile on every builder.
set -eu
profiles=$1
target=$2
revision=$3
dest=$4
metadata=$profiles/$target.txt

field() {
    # Duplicate fields are ambiguous, even if one matches the expected value.
    awk -v key="$1" '$1 == key { value=$2; count++; if (NF != 2) bad=1 }
        END { if (bad || count != 1) exit 1; print value }' "$metadata"
}

case $target in
    *-windows-gnu) workload=tools/clang/lib/Sema/CMakeFiles/obj.clangSema.dir/Sema.cpp.obj ;;
    *) workload=clang/utils/perf-training ;;
esac
if [ ! -f "$metadata" ] || [ "$(field llvm)" != "$revision" ] ||
    [ "$(field target)" != "$target" ] || [ "$(field workload)" != "$workload" ] ||
    ! field source | grep -Eq '^[0-9a-f]{40}$' ||
    ! field seed | grep -Eq '^[0-9a-f]{64}$' ||
    ! field instrumented | grep -Eq '^[0-9a-f]{64}$'; then
    echo "cross: missing or invalid profile provenance in $metadata" >&2
    exit 1
fi

scratch=$(mktemp -d "$dest/.profile.XXXXXXXX")
trap 'rm -rf "$scratch"' EXIT
(cd "$scratch" && cmake -E tar xf "$profiles/$target.tar.xz" -- clang.profdata)
test -s "$scratch/clang.profdata"
digest=$(cmake -E sha256sum "$scratch/clang.profdata")
if [ "$(field sha256)" != "${digest%% *}" ]; then
    echo "cross: profile for $target does not match $metadata" >&2
    exit 1
fi
mv "$scratch/clang.profdata" "$dest/clang.profdata"
