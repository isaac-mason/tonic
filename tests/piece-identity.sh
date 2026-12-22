#!/bin/sh
set -eu

if [ "$#" -gt 1 ]; then
    echo "usage: $0 [tonic built from this checkout]" >&2
    exit 2
fi

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/tonic-piece-identity.XXXXXX")
trap 'rm -rf "$scratch"' EXIT HUP INT TERM
case $(uname -s) in
MINGW* | MSYS* | CYGWIN*) scratch=$(cygpath -m "$scratch") ;;
esac

fail() {
    echo "piece-identity: $*" >&2
    exit 1
}

identity() {
    (
        cd "$scratch"
        cmake "-DSOURCE=$1" "-DLLVM_PREFIXES=${2:-}" -DOUTPUT=identity.cpp -P "$repo/cmake/PieceIdentity.cmake" || exit 1
        sed 's/.*"\(.*\)".*/\1/' identity.cpp
    )
}

cat > "$scratch/inputs.cmake" <<'EOF'
include("${REPO}/cmake/PieceIdentity.cmake")
tonic_piece_identity_inputs(inputs "${REPO}")
list(JOIN inputs "\n" lines)
file(WRITE inputs.txt "${lines}\n")
EOF
(cd "$scratch" && cmake "-DREPO=$repo" -P inputs.cmake)
tr -d '\r' < "$scratch/inputs.txt" | LC_ALL=C sort > "$scratch/inputs"
(
    cd "$repo"
    find lib/libc src tools/pieces -type f ! -name .DS_Store
    printf '%s\n' CMakeLists.txt bootstrap cross pins tools/config_site.cmake tools/stage-install.sh tools/stage-pieces.sh
) | LC_ALL=C sort > "$scratch/expected-inputs"
diff "$scratch/expected-inputs" "$scratch/inputs" >&2 || fail "the identity does not cover every input"

tree=$scratch/tree
mkdir -p "$tree/tools" "$tree/lib/libc/musl" "$tree/lib/libc/glibc"
cp "$repo/CMakeLists.txt" "$repo/bootstrap" "$repo/cross" "$repo/pins" "$tree/"
cp -R "$repo/src" "$tree/src"
cp -R "$repo/tools/pieces" "$tree/tools/pieces"
cp "$repo/tools/config_site.cmake" "$repo/tools/stage-install.sh" "$repo/tools/stage-pieces.sh" "$tree/tools/"
cp -R "$repo/lib/libc/musl/crt" "$tree/lib/libc/musl/crt"
cp "$repo/lib/libc/glibc/abilists" "$tree/lib/libc/glibc/"
original=$(identity "$tree")
[ "${#original}" -eq 64 ]

for file in CMakeLists.txt bootstrap cross pins tools/config_site.cmake tools/stage-install.sh tools/stage-pieces.sh \
    tools/pieces/asan-sources.txt tools/pieces/cxx.inputs src/driver.cpp \
    lib/libc/musl/crt/crt1.c lib/libc/glibc/abilists; do
    cp "$tree/$file" "$scratch/saved"
    echo >> "$tree/$file"
    if [ "$(identity "$tree")" = "$original" ]; then
        fail "$file does not change the identity"
    fi
    cp "$scratch/saved" "$tree/$file"
done
[ "$(identity "$tree")" = "$original" ]

mkdir -p "$scratch/llvm/lib/cmake" "$scratch/clang/lib64" "$scratch/moved"
echo one > "$scratch/llvm/lib/libLLVMCore.a"
echo one > "$scratch/clang/lib64/clangBasic.lib"
prefixes="$scratch/llvm;$scratch/clang"
one=$(identity "$tree" "$prefixes")
[ "${one%% *}" = "$original" ] && [ "${#one}" -eq 129 ] || fail "LLVM is not beside the identity of the sources"
cp -R "$scratch/llvm" "$scratch/clang" "$scratch/moved/"
[ "$(identity "$tree" "$scratch/moved/clang;$scratch/moved/llvm")" = "$one" ] || fail "the place of LLVM changes the identity"
echo other > "$scratch/llvm/lib/libunrelated.a"
[ "$(identity "$tree" "$prefixes")" = "$one" ] || fail "a library outside LLVM changes the identity"
echo two > "$scratch/clang/lib64/clangBasic.lib"
[ "$(identity "$tree" "$prefixes")" != "$one" ] || fail "another LLVM has the same identity"
mkdir "$scratch/empty"
if identity "$tree" "$scratch/empty" > /dev/null 2>&1; then
    fail "an LLVM without libraries has an identity"
fi

mv "$tree/src/driver.cpp" "$tree/src/renamed.cpp"
[ "$(identity "$tree")" != "$original" ]
mv "$tree/src/renamed.cpp" "$tree/src/driver.cpp"
for file in src/driver.cpp bootstrap tools/pieces/asan-sources.txt; do
    awk '{ printf "%s\r\n", $0 }' "$repo/$file" > "$tree/$file"
    [ "$(identity "$tree")" = "$original" ] || fail "line endings in $file change the identity"
    cp "$repo/$file" "$tree/$file"
done
: > "$tree/lib/libc/.DS_Store"
[ "$(identity "$tree")" = "$original" ] || fail "a Finder file changes the identity"

if [ -e "$repo/.git" ]; then
    (cd "$repo" && git ls-files lib | git check-attr --stdin text) > "$scratch/attributes"
    [ -s "$scratch/attributes" ] || fail "git tracks no file in lib"
    if grep -v ': text: unset$' "$scratch/attributes" | head -n 5 | grep . >&2; then
        fail "git may convert line endings in lib"
    fi
fi

if [ "$#" -eq 1 ] && ! grep -Fqa "$(identity "$repo")" "$1"; then
    fail "$1 does not carry the identity of its sources"
fi
echo "piece-identity: PASS"
