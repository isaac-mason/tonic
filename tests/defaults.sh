#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/pins"
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

cat > defaults.c <<'EOF'
#if __PIE__ != 2 || __PIC__ != 2
#error expected position independent code for musl
#endif
const char *version = __VERSION__;
const char *date = __DATE__;
const char *path = __FILE__;
EOF
SOURCE_DATE_EPOCH=86400 "$tonic" cc -target x86_64-linux-musl -S -emit-llvm "$PWD/defaults.c" -o defaults.ll
grep -Fq '!llvm.ident' defaults.ll
grep -Fq "Clang ${llvm_tag#llvmorg-} (https://github.com/llvm/llvm-project $llvm_commit)" defaults.ll
grep -Fq 'Jan  2 1970' defaults.ll
grep 'private.*defaults.c' defaults.ll | grep -Eq '[/\\]defaults.c'

cat > visibility.cpp <<'EOF'
#include <__config>
_LIBCPP_HIDDEN int hidden() { return 1; }
EOF
"$tonic" c++ -target x86_64-linux-musl -S -emit-llvm visibility.cpp -o visibility.ll
grep -E 'define .*hidden .*@_Z6hiddenv' visibility.ll >/dev/null
