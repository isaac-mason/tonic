#!/bin/sh
set -eu

if [ "$#" -ne 4 ]; then
    echo "usage: $0 <tonic> <oracle-resinator> <oracle-lib> <corpus-list>" >&2
    exit 2
fi

abspath() {
    case "$1" in
    /*) printf '%s' "$1" ;;
    *) printf '%s/%s' "$(pwd)" "$1" ;;
    esac
}

tonic=$(abspath "$1")
oracle=$(abspath "$2")
oracle_lib=$(abspath "$3")
corpus_list=$4

if [ ! -f "$corpus_list" ]; then
    echo "missing corpus list: $corpus_list" >&2
    exit 2
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/out"

list="$work/corpus.txt"
if grep -q '^[[:space:]]*{' "$corpus_list"; then
    python3 - "$corpus_list" > "$list" <<'PY'
import json, sys
data = json.load(open(sys.argv[1]))
if isinstance(data, dict):
    for entries in data.values():
        for entry in entries:
            print(entry["file"])
elif isinstance(data, list):
    for entry in data:
        print(entry if isinstance(entry, str) else entry["file"])
PY
else
    cp "$corpus_list" "$list"
fi

extra_flag=""
if [ "${RC_ORACLE_NO_PREPROCESS:-0}" = "1" ]; then
    extra_flag="/:no-preprocess"
fi

tbase=$(basename "$tonic")
obase=$(basename "$oracle")

strip_prefix() {
    line=$1
    case "$line" in
    "$tbase rc: "*) line=${line#"$tbase rc: "} ;;
    "$tbase: "*) line=${line#"$tbase: "} ;;
    "$obase: "*) line=${line#"$obase: "} ;;
    "tonic rc: "*) line=${line#"tonic rc: "} ;;
    "tonic: "*) line=${line#"tonic: "} ;;
    "zig rc: "*) line=${line#"zig rc: "} ;;
    "resinator: "*) line=${line#"resinator: "} ;;
    esac
    printf '%s' "$line"
}

first_line() {
    awk 'NF { sub(/^[ \t\r]+/, ""); sub(/[ \t\r]+$/, ""); print; exit }' "$1" 2>/dev/null || true
}

idx=0
identical=0
both_fail_count=0
differ=0

while IFS= read -r file || [ -n "$file" ]; do
    file=$(printf '%s' "$file" | tr -d '\r')
    case "$file" in
    "") continue ;;
    *.rc) ;;
    *) continue ;;
    esac
    idx=$((idx + 1))
    tag=$idx
    mkdir -p "$work/out/$tag"
    t_out="$work/out/$tag/tonic.res"
    o_out="$work/out/$tag/oracle.res"
    t_log="$work/out/$tag/tonic.log"
    o_log="$work/out/$tag/oracle.log"
    cwd=$(dirname "$file")
    bn=$(basename "$file")
    trc=0
    (cd "$cwd" && "$tonic" rc $extra_flag /fo "$t_out" "$bn") >"$t_log" 2>&1 || trc=$?
    orc=0
    (cd "$cwd" && "$oracle" "--zig-lib=$oracle_lib" $extra_flag /fo "$o_out" "$bn") >"$o_log" 2>&1 || orc=$?
    t_line=$(strip_prefix "$(first_line "$t_log")")
    o_line=$(strip_prefix "$(first_line "$o_log")")

    if [ "$trc" -eq 0 ] && [ "$orc" -eq 0 ]; then
        if [ -f "$t_out" ] && [ -f "$o_out" ] && cmp -s "$t_out" "$o_out"; then
            outcome=identical
            identical=$((identical + 1))
        else
            outcome=differ
            differ=$((differ + 1))
        fi
    elif [ "$trc" -ne 0 ] && [ "$orc" -ne 0 ]; then
        if [ "$trc" -eq "$orc" ] && [ "$t_line" = "$o_line" ]; then
            outcome=both_fail
            both_fail_count=$((both_fail_count + 1))
        else
            outcome=differ
            differ=$((differ + 1))
        fi
    elif [ "$trc" -eq 0 ]; then
        outcome=only_tonic_succeeds
        differ=$((differ + 1))
    else
        outcome=only_oracle_succeeds
        differ=$((differ + 1))
    fi
    printf '[%d] %-20s %s\n' "$tag" "$outcome" "$file"
    if [ "$outcome" = differ ]; then
        printf '    tonic:  %s\n' "$t_line"
        printf '    oracle: %s\n' "$o_line"
    fi
done < "$list"

printf 'identical %d, both-fail %d, differ %d\n' "$identical" "$both_fail_count" "$differ"
[ "$differ" -eq 0 ]
