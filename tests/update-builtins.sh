#!/bin/sh
set -eu

source_root=$(cd -P "$(dirname "$0")/.." && pwd)
tonic=${TONIC_EXECUTABLE:-$source_root/build/stage1/out/tonic}
if [ ! -x "$tonic" ]; then
    echo "update-builtins: $tonic is missing; run ./bootstrap first, or set TONIC_EXECUTABLE" >&2
    exit 1
fi
tonic=$(cd -P "$(dirname "$tonic")" && pwd)/$(basename "$tonic")

work=$(mktemp -d "${TMPDIR:-/tmp}/tonic-update-builtins.XXXXXX")
work=$(cd -P "$work" && pwd)
trap 'rm -rf "$work"' EXIT HUP INT TERM
cp "$source_root/update" "$source_root/pins" "$work/"
mkdir -p "$work/tools" "$work/build"
cp "$source_root/tools/capture-builtins.sh" "$source_root/tools/stage-pieces.sh" \
    "$source_root/tools/llvm_source.sh" "$source_root/tools/fetch.sh" "$work/tools/"
cp -R "$source_root/tools/pieces" "$work/tools/pieces"
chmod +x "$work/update" "$work/tools/capture-builtins.sh" "$work/tools/stage-pieces.sh"
ln -s "$source_root/llvm-project" "$work/llvm-project"
ln -s "$source_root/lib" "$work/lib"
cd "$work"
. ./pins

fail() {
    echo "update-builtins: $*" >&2
    exit 1
}

run_check() {
    TONIC_EXECUTABLE="$tonic" TONIC_BUILD="$work/build" "$work/update" --check llvm
}

run_check > check-head.log
grep -Fxq "ok: llvm" check-head.log || {
    cat check-head.log >&2
    fail "update --check llvm did not pass on HEAD"
}
echo "case 1: update --check llvm passes on HEAD"

list_file=tools/pieces/builtins-x86_64-linux-none.txt
cp "$list_file" list.orig
awk 'NR == 1 { sub(/ -O3 /, " -O2 ") } { print }' list.orig > "$list_file"
if run_check > mutant.log 2>&1 || grep -q '^ok:' mutant.log; then
    cat mutant.log >&2
    fail "update --check llvm accepted a changed builtins flag"
fi
grep -Fq "differs: tools/pieces/builtins-x86_64-linux-none.txt" mutant.log || {
    cat mutant.log >&2
    fail "mutant check did not name the changed builtins list"
}
grep -Fq -- " -O2 " mutant.log && grep -Fq -- " -O3 " mutant.log || {
    cat mutant.log >&2
    fail "mutant check did not print a diff"
}
echo "case 2: update --check llvm rejects one changed flag with a diff"

TONIC_EXECUTABLE="$tonic" TONIC_BUILD="$work/build" "$work/update" llvm "$llvm_tag"
for list in "$source_root"/tools/pieces/builtins-*.txt; do
    name=${list##*/}
    cmp "$list" "$work/tools/pieces/$name" || fail "update llvm did not regenerate $name"
done
cmp "$source_root/pins" "$work/pins" || fail "update llvm changed the pinned tag"
run_check > check-regenerated.log
grep -Fxq "ok: llvm" check-regenerated.log || {
    cat check-regenerated.log >&2
    fail "update --check llvm did not pass after regeneration"
}
echo "case 3: update llvm regenerates all 12 builtins lists"

cp tools/pieces/asan.inputs asan.inputs.orig
printf 'llvm:no/such/input llvm/no/such/input\n' >> tools/pieces/asan.inputs
if run_check > missing-input.log 2>&1 || grep -q '^ok:' missing-input.log; then
    cat missing-input.log >&2
    fail "update --check llvm accepted a missing llvm input"
fi
grep -Fq "missing llvm input: no/such/input" missing-input.log || {
    cat missing-input.log >&2
    fail "missing llvm input was not named"
}
cp asan.inputs.orig tools/pieces/asan.inputs
echo "case 4: update --check llvm rejects a missing llvm input"

cp tools/pieces/asan-sources.txt asan-sources.orig
printf 'no-such-source.c\n' >> tools/pieces/asan-sources.txt
if run_check > missing-staged.log 2>&1 || grep -q '^ok:' missing-staged.log; then
    cat missing-staged.log >&2
    fail "update --check llvm accepted a missing staged source"
fi
grep -Fq "missing staged source: llvm/compiler-rt/lib/no-such-source.c" missing-staged.log || {
    cat missing-staged.log >&2
    fail "missing staged source was not named"
}
cp asan-sources.orig tools/pieces/asan-sources.txt

cp "$list_file" builtins.orig
printf 'no-such-builtin.c.o no-such-builtin.c -O2\n' >> "$list_file"
if run_check > missing-builtin.log 2>&1 || grep -q '^ok:' missing-builtin.log; then
    cat missing-builtin.log >&2
    fail "update --check llvm accepted a missing builtins source"
fi
grep -Fq "missing staged source: llvm/compiler-rt/lib/builtins/no-such-builtin.c" missing-builtin.log || {
    cat missing-builtin.log >&2
    fail "missing builtins source was not named"
}
cp builtins.orig "$list_file"
echo "case 5: update --check llvm rejects missing staged sources"

cp tools/pieces/staged.txt staged.orig
printf 'no/such/destination\n' >> tools/pieces/staged.txt
if run_check > staged.log 2>&1 || grep -q '^ok:' staged.log; then
    cat staged.log >&2
    fail "update --check llvm accepted a stale staged inventory"
fi
grep -Fq "differs: tools/pieces/staged.txt" staged.log || {
    cat staged.log >&2
    fail "stale staged inventory was not named"
}
cp staged.orig tools/pieces/staged.txt
echo "case 6: update --check llvm compares the staged inventory"
sh -n "$work/tools/stage-pieces.sh" "$work/tools/capture-builtins.sh" "$work/update"
echo "update-builtins: PASS"
