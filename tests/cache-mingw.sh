#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

crt="crt2.o dllcrt2.o libmingw32.a"
always="api-ms-win-crt-conio-l1-1-0 api-ms-win-crt-convert-l1-1-0 api-ms-win-crt-environment-l1-1-0
api-ms-win-crt-filesystem-l1-1-0 api-ms-win-crt-heap-l1-1-0 api-ms-win-crt-locale-l1-1-0 api-ms-win-crt-math-l1-1-0
api-ms-win-crt-multibyte-l1-1-0 api-ms-win-crt-private-l1-1-0 api-ms-win-crt-process-l1-1-0 api-ms-win-crt-runtime-l1-1-0
api-ms-win-crt-stdio-l1-1-0 api-ms-win-crt-string-l1-1-0 api-ms-win-crt-time-l1-1-0 api-ms-win-crt-utility-l1-1-0
advapi32 kernel32 ntdll shell32 user32"
imports=
for library in $always pathcch api-ms-win-core-winrt-l1-1-0; do
    imports="$imports $library.lib"
done

check_layout() {
    { entries build "$out/$1/trace" $imports; entries hit "$out/$1/trace" $imports; } > "$scratch/directories"
    python3 - "$install/lib/libc/mingw" "$scratch/directories" "$1" $always <<'PY'
import pathlib
import sys

definitions, listed, label, *always = sys.argv[1:]
definitions = pathlib.Path(definitions)
merged = {}
for line in (definitions / "merged-import-libs.txt").read_text().splitlines():
    name, *parts = line.split() or [""]
    merged[name] = parts
single, total, aliases = [], 0, 0
for directory in pathlib.Path(listed).read_text().split():
    files = sorted(pathlib.Path(directory).iterdir())
    wrong = [file.name for file in files if file.suffix != ".lib"]
    if wrong:
        sys.exit(f"{label}: {directory} also holds {wrong}")
    if len(files) == 1:
        single.append(files[0].stem)
    total += len(files)
    for file in files:
        parts = merged.get(file.stem, [])
        if len(parts) == 1 and parts[0] != file.stem:
            aliases += 1
            if file.read_bytes() != file.with_name(parts[0] + ".lib").read_bytes():
                sys.exit(f"{label}: {file.name} is not {parts[0]}.lib")
        elif not any((definitions / folder / (file.stem + suffix)).exists()
                     for folder in ("libarm64", "lib64", "lib-common") for suffix in (".def", ".def.in")):
            sys.exit(f"{label}: {file.name} has no definition")
if sorted(single) != sorted(always) or (total, aliases) != (30, 1):
    sys.exit(f"{label}: {total} libraries, {aliases} of them an alias, and one entry each for {sorted(single)}")
print(f"{label}: 22 entries hold 30 libraries, 1 of them an alias")
PY
}

cold_links hello 22 "$crt $imports" cc -target x86_64-windows-gnu "$hello_source"
expect_pieces hello 0 2 $crt
expect_pieces hello 0 20 $imports

cached_link x86_64 cc -target x86_64-windows-gnu "$hello_source" -lpathcch -lruntimeobject
expect_pieces x86_64 2 20 $imports
cached_link aarch64 cc -target aarch64-windows-gnu "$hello_source" -lpathcch -lruntimeobject
expect_pieces aarch64 22 0 $imports
expect_pieces aarch64 2 0 $crt
cached_link aarch64-warm cc -target aarch64-windows-gnu "$hello_source" -lpathcch -lruntimeobject
expect_pieces aarch64-warm 0 22 $imports
same_program aarch64 aarch64-warm
for arch in x86_64 aarch64; do
    check_layout "$arch"
done

for arch in x86_64 aarch64; do
    cached_link "dll-$arch" cc -target "$arch-windows-gnu" -shared "$programs/library.c"
    expect_pieces "dll-$arch" 1 1 $crt
    expect_pieces "dll-$arch" 1 0 dllcrt2.o
done
echo "links: a program and a library on each machine build crt2.o, dllcrt2.o and libmingw32.a once"

printf '\n/* cache-mingw source change */\n' >> "$install/lib/libc/mingw/crt/crtexe.c"
cached_link edited cc -target x86_64-windows-gnu "$hello_source"
expect_pieces edited 1 1 $crt
expect_pieces edited 1 0 crt2.o
echo "edited: a change to crtexe.c rebuilds crt2.o"

for file in shell32.def api-ms-win-crt-convert-l1-1-0.def.in; do
    case $file in
    *.in) comment='// a change' ;;
    *) comment='; a change' ;;
    esac
    printf '\n%s\n' "$comment" >> "$install/lib/libc/mingw/lib-common/$file"
    cached_link edited cc -target x86_64-windows-gnu "$hello_source"
    expect_pieces edited 1 19 $imports
    expect_pieces edited 1 0 "${file%%.*}.lib"
    echo "edited: a change to $file rebuilds its library"
done

list=$install/lib/libc/mingw/merged-import-libs.txt
mv "$list" "$scratch/merged"
if cached_link unlisted cc -target x86_64-windows-gnu "$hello_source" -lruntimeobject || ! grep -Fq "read '" "$out/unlisted/trace"; then
    echo "cache-mingw: a missing merged-import-libs.txt is not named" >&2
    exit 1
fi
mv "$scratch/merged" "$list"

move_install
moved_link edited "$crt $imports" cc -target x86_64-windows-gnu "$hello_source"
cat > "$scratch/exit.c" <<'SOURCE'
int __stdcall ExitProcess(unsigned);
void mainCRTStartup(void) { ExitProcess(3); }
SOURCE
check_unwritable_cache x86_64-windows-gnu "failed to build kernel32: " -nostdlib "$scratch/exit.c" -lkernel32
echo "cache-mingw: PASS"
