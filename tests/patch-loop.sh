#!/bin/sh
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/tools/llvm_source.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

upstream=$work/upstream
git init -q "$upstream"
git -C "$upstream" config user.name Test
git -C "$upstream" config user.email test@example.org
for source in $llvm_sources; do
    mkdir -p "$upstream/$source"
    echo keep > "$upstream/$source/.keep"
done
for group in top runtimes cross; do
    for index in 1 2 3; do
        echo base > "$upstream/llvm/$group-$index.txt"
    done
done
git -C "$upstream" add .
git -C "$upstream" commit -qm fixture
git -C "$upstream" tag fixture
commit=$(git -C "$upstream" rev-parse HEAD)

make_patch() {
    file=$1
    label=$2
    printf -- '--- a/llvm/%s.txt\n+++ b/llvm/%s.txt\n@@ -1 +1,2 @@\n base\n+%s\n' "$file" "$file" "$label"
}

check_case() {
    name=$1
    top=$2
    runtimes=$3
    cross=$4
    case_dir=$work/case-$name
    patches=$case_dir/patches
    checkout=$case_dir/checkout
    mkdir -p "$patches/runtimes" "$patches/cross"
    for group in top runtimes cross; do
        case $group in
        top) count=$top; directory=$patches ;;
        runtimes) count=$runtimes; directory=$patches/runtimes ;;
        cross) count=$cross; directory=$patches/cross ;;
        esac
        for index in 1 2 3; do
            if [ "$index" -le "$count" ]; then
                make_patch "$group-$index" "applied $group-$index" > "$directory/$group-$index.patch"
            fi
        done
    done
    git clone -q "$upstream" "$checkout"
    llvm_checkout "$checkout" fixture "$commit" "$patches"
    llvm_checkout "$checkout" fixture "$commit" "$patches"
    for group in top runtimes cross; do
        case $group in
        top) count=$top ;;
        runtimes) count=$runtimes ;;
        cross) count=$cross ;;
        esac
        for index in 1 2 3; do
            file=$checkout/llvm/$group-$index.txt
            if [ "$index" -le "$count" ]; then
                printf 'base\napplied %s-%s\n' "$group" "$index" > "$case_dir/$group-$index.expected"
            else
                echo base > "$case_dir/$group-$index.expected"
            fi
            cmp "$file" "$case_dir/$group-$index.expected"
        done
    done
    echo "$name: ok"
}

check_case zero 0 0 0
check_case one-top 1 0 0
check_case one-each 1 1 1
check_case one-middle 0 1 1
check_case several 3 3 3
