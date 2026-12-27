#!/bin/sh
set -eu

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "usage: $0 <tonic> [<source tree it was built from>]" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
source=$(cd "${2:-$here/..}" && pwd)
. "$here/host.sh"
python=$(command -v python3 || command -v python)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/tonic-piece-stale.XXXXXX")
scratch=$(cd "$scratch" && pwd)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM
install=$scratch/install
tonic=$install/$(basename "$1")
tree=$scratch/tree
crt=lib/libc/musl/crt
failed=0

fail() {
    echo "piece-stale: $*" >&2
    exit 1
}

identity() {
    (
        cd "$scratch"
        cmake "-DSOURCE=$1" -DOUTPUT=identity.cpp -P "$source/cmake/PieceIdentity.cmake"
        sed 's/.*"\(.*\)".*/\1/' identity.cpp
    )
}

mkdir -p "$install" "$tree/tools" "$tree/lib"
cp "$1" "$tonic"
copy_tree "$(dirname "$1")/lib" "$install/lib"
for input in CMakeLists.txt bootstrap cross pins; do
    cp "$source/$input" "$tree/$input"
done
cp "$source"/tools/*.* "$tree/tools/"
cp -R "$source/tools/pieces" "$tree/tools/pieces"
cp -R "$source/src" "$tree/src"
cp -R "$source/lib/libc" "$tree/lib/libc"

current=$(identity "$source")
grep -Fqa "$current" "$tonic" || fail "$1 was not built from $source"
[ "$(identity "$tree")" = "$current" ] || fail "a copy of the sources has another identity"

rebuild() {
    next=$(identity "$tree")
    "$python" - "$tonic" "$current" "$next" <<'EOF'
import os
import sys

path, old, new = sys.argv[1:]
with open(path, "rb") as file:
    contents = file.read()
if old.encode() not in contents:
    sys.exit("piece-stale: the identity is not in " + path)
with open(path + ".new", "wb") as file:
    file.write(contents.replace(old.encode(), new.encode()))
os.chmod(path + ".new", 0o755)
EOF
    "$python" -B "$here/move.py" "$tonic.new" "$tonic"
    if [ "$host_os" = macos ]; then
        codesign --force --sign - "$tonic" 2> "$scratch/codesign" || fail "$(cat "$scratch/codesign")"
    fi
    current=$next
}

package_times() {
    find "$install/lib/libc/musl" -exec env TZ=UTC touch -t 198001010000 {} +
}

link() {
    (cd "$scratch" && TONIC_GLOBAL_CACHE_DIR="$scratch/$1" "$tonic" cc -target x86_64-linux-musl -nodefaultlibs program.c -o "$2")
}

replace() {
    cat "$scratch/$1" > "$tree/$crt/$1"
    cat "$scratch/$1" > "$install/$crt/$1"
    package_times
    rebuild
}

check() {
    link cache "$1"
    link "empty-$1" "$1.expected"
    if cmp -s "$scratch/$previous" "$scratch/$1.expected"; then
        fail "$2 does not change the program"
    fi
    if cmp "$scratch/$1" "$scratch/$1.expected"; then
        echo "ok: $2 rebuilds crt1.o"
    else
        echo "piece-stale: a stale crt1.o was used after $2" >&2
        failed=1
    fi
    previous=$1.expected
}

cat > "$scratch/program.c" <<'EOF'
int main(void) { return 0; }
int __libc_start_main(void) { return 0; }
void _init(void) {}
void _fini(void) {}
EOF
package_times
link cache first
previous=first

sed 's/(void \*)(p+1)/(void *)(p+3)/' "$source/$crt/crt1.c" > "$scratch/crt1.c"
[ "$(wc -c < "$scratch/crt1.c")" -eq "$(wc -c < "$source/$crt/crt1.c")" ] || fail "the edit changed the size of crt1.c"
replace crt1.c
check edited "an edit of crt1.c that keeps its size and time"

{
    cat "$source/lib/libc/musl/arch/x86_64/crt_arch.h"
    printf '%s\n' '__asm__(".text\n.ascii \"shadowed\"\n");'
} > "$scratch/crt_arch.h"
replace crt_arch.h
check shadowed "a new header that hides another one"

[ "$failed" -eq 0 ] || exit 1
echo "piece-stale: PASS"
