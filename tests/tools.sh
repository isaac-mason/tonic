#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
out=$(mkdir -p "$2" && cd "$2" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [ "$host_os" = windows ]; then
    out=$(cygpath -am "$out")
    work=$(cygpath -am "$work")
    export MSYS2_ARG_CONV_EXCL='/list;/out:'
fi

check_usage() {
    if grep -Fq 'usage: tonic' "$1"; then
        echo "usage line printed: $2" >&2
        exit 1
    fi
}

cat > "$work/x.def" <<'EOF'
LIBRARY x.dll
EXPORTS
    first
    second
EOF

"$tonic" dlltool -m i386:x86-64 -d "$work/x.def" -l "$out/tonic.lib" 2> "$work/dlltool.err"
check_usage "$work/dlltool.err" dlltool
"$tonic" lib /list "$out/tonic.lib" > "$out/list.txt" 2> "$work/list.err"
check_usage "$work/list.err" 'lib /list'

echo 'int first(void) { return 1; }' > "$work/first.c"
echo 'int second(void) { return 2; }' > "$work/second.c"
"$tonic" cc -target x86_64-windows-gnu -c "$work/first.c" -o "$work/first.obj"
"$tonic" cc -target x86_64-windows-gnu -c "$work/second.c" -o "$work/second.obj"
(cd "$work" && "$tonic" lib /out:"$out/tonic2.lib" first.obj second.obj) 2> "$work/lib.err"
check_usage "$work/lib.err" 'lib /out:'

echo 'int entry(void) { return 0; }' > "$work/unit.c"
"$tonic" cc -target x86_64-linux-musl -c "$work/unit.c" -o "$work/unit.o"
"$tonic" objcopy -S "$work/unit.o" "$out/objcopy.o" 2> "$work/objcopy.err"
check_usage "$work/objcopy.err" objcopy
"$tonic" strip "$out/objcopy.o" -o "$work/stripped.o" || { echo "strip did not run" >&2; exit 1; }
if LC_ALL=C grep -aq entry "$work/stripped.o"; then
    echo "strip kept the entry symbol" >&2
    exit 1
fi
"$tonic" cc -target aarch64-macos -dynamiclib "$work/unit.c" -o "$work/unit.dylib"
"$tonic" install_name_tool -id @rpath/unit.dylib "$work/unit.dylib" || { echo "install_name_tool did not run" >&2; exit 1; }
LC_ALL=C grep -aq '@rpath/unit.dylib' "$work/unit.dylib"

{
    printf 'tonic.lib %s\n' "$(digest "$out/tonic.lib")"
    printf 'list.txt %s\n' "$(digest "$out/list.txt")"
    printf 'tonic2.lib %s\n' "$(digest "$out/tonic2.lib")"
    printf 'objcopy.o %s\n' "$(digest "$out/objcopy.o")"
} > "$out/tools.txt"

if [ "${3:-}" != "" ]; then
    llvm_bin=$(cd "$3" && pwd)
    suffix=
    if [ -x "$llvm_bin/llvm-dlltool.exe" ]; then suffix=.exe; fi
    dlltool="$llvm_bin/llvm-dlltool$suffix"
    lib="$llvm_bin/llvm-lib$suffix"
    objcopy="$llvm_bin/llvm-objcopy$suffix"

    "$dlltool" -m i386:x86-64 -d "$work/x.def" -l "$work/upstream.lib"
    cmp "$out/tonic.lib" "$work/upstream.lib"
    "$lib" /list "$out/tonic.lib" > "$work/upstream.list"
    cmp "$out/list.txt" "$work/upstream.list"
    (cd "$work" && "$lib" /out:upstream2.lib first.obj second.obj)
    cmp "$out/tonic2.lib" "$work/upstream2.lib"
    "$objcopy" -S "$work/unit.o" "$work/upstream-objcopy.o"
    cmp "$out/objcopy.o" "$work/upstream-objcopy.o"
    echo "upstream equal" >> "$out/tools.txt"
fi
