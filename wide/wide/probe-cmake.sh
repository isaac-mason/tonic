#!/usr/bin/env bash
# The compiler wrapper of the CMake toolchain file: green with the patch, red with its fault, then the projects that need it.
set -uo pipefail
. "$(dirname "$0")/common.sh"
repository=$(cd "$wide/../.." && pwd)
out=$W/results/cmake-compiler-alone
mkdir -p "$out"
cd "$repository"
failed=0
git apply "$wide/cmake-compiler-alone.patch" || exit 1
if sh tests/cmake-checks.sh "$TONIC" > "$out/green.log" 2>&1; then echo "green with the fix"; else echo "NOT green with the fix"; tail -40 "$out/green.log"; failed=1; fi
git apply tests/faults/cmake-compiler-alone.patch || exit 1
if sh tests/cmake-checks.sh "$TONIC" > "$out/red.log" 2>&1; then echo "NOT red with the fault"; failed=1; fi
line=$(sed -n 's/^cmake-compiler-alone |.*| //p' tests/faults/table.txt)
if grep -F "$line" "$out/red.log"; then echo "red with the fault"; else echo "the wanted line is missing: $line"; failed=1; fi
git apply -R tests/faults/cmake-compiler-alone.patch
for name in ar cmake-macos; do
    case $name in
    ar) sh tests/cmake-ar.sh "$TONIC" > "$out/$name.log" 2>&1 ;;
    *) python3 -B tests/cmake-macos.py "$TONIC" > "$out/$name.log" 2>&1 ;;
    esac && echo "$name passed" || { echo "$name FAILED"; tail -20 "$out/$name.log"; failed=1; }
done
printf '#!/bin/sh\nexec "%s" cc -target x86_64-linux-gnu "$@"\n' "$TONIC" > "$W/wrapped"
chmod +x "$W/wrapped"
echo 'int main(void) { return 0; }' > "$W/small.c"
cost() { local begin; begin=$(date +%s%N); for _ in $(seq 200); do "$@" -c "$W/small.c" -o "$W/small.o"; done; echo "$(( ($(date +%s%N) - begin) / 200000 )) us each: $*"; }
for _ in 1 2 3; do cost "$TONIC" cc -target x86_64-linux-gnu; cost "$W/wrapped"; done | tee "$out/cost.txt"
cp cmake/tonic.cmake "$TONIC_ROOT/cmake/tonic.cmake"
bash "$wide/run.sh" "$@" || failed=1
exit $failed
