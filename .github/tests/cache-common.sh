#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/cache-common-test.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/tests" "$work/tools" "$work/llvm-project" "$work/install/lib"
cp "$root/tests/cache-common.sh" "$root/tests/host.sh" "$root/tests/move.py" "$work/tests/"
echo tonic > "$work/install/tonic"
echo 'test -f "$2/../tonic" && echo staged' > "$work/tools/stage-pieces.sh"
for directory in "" "$work"; do
    if [ -n "$directory" ]; then export TMPDIR="$directory"; else unset TMPDIR; fi
    [ "$(sh "$work/tests/cache-common.sh" "$work/install/tonic" "$work/install/lib")" = staged ]
done

cat > "$work/install/tonic" <<'EOF'
#!/bin/sh
while [ "$1" != -o ]; do shift; done
echo program > "$2"
entry=$TONIC_GLOBAL_CACHE_DIR/o/1
mkdir -p "$TONIC_GLOBAL_CACHE_DIR/o"
action=hit
if mkdir "$entry" 2> /dev/null; then action=build; fi
touch "$entry/liba.a"
if [ -n "${FAKE_REBUILDS:-}" ]; then action=build; fi
if [ -n "${FAKE_PROGRAM:-}" ]; then echo "$2" > "$2"; fi
echo "1 $action $entry 0.1" >&2
echo "1 hit $entry 0.1" >&2
EOF
chmod +x "$work/install/tonic"
cat > "$work/tests/counts.sh" <<'EOF'
. "$(dirname "$0")/cache-common.sh"
cold_links first 1 liba.a cc
expect_pieces first 0 1 liba.a
expect_pieces first 0 0 libb.a
move_install
moved_link first liba.a cc
EOF
counts() {
    TONIC_LLVM_SOURCE=none sh "$work/tests/counts.sh" "$work/install/tonic" "$work/install/lib" > "$work/log" 2>&1
}
counts || { cat "$work/log"; exit 1; }
if FAKE_REBUILDS=1 counts; then echo "a piece built by every link passed"; exit 1; fi
grep -q "built 4 pieces, expected 1" "$work/log"
if FAKE_PROGRAM=1 counts; then echo "links that make different programs passed"; exit 1; fi
grep -q "are different programs" "$work/log"
echo "cache-common tests: ok"
