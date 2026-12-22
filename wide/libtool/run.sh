#!/usr/bin/env bash
set -uo pipefail
tonic=$1
arch=$2
here=$(cd "$(dirname "$0")" && pwd)
work=$3
case $arch in x86_64) emulation=i386pep ;; aarch64) emulation=arm64pe ;; esac
libtool --version | sed -n 1p
automake --version | sed -n 1p
mkdir -p "$work/source/m4" "$work/source/build-aux"
cp "$here/project/"* "$work/source/"
(cd "$work/source" && autoreconf -fi) > "$work/autoreconf.log" 2>&1 || { cat "$work/autoreconf.log"; exit 1; }

try() {
    local name=$1 setting=$2
    local build=$work/$name
    mkdir "$build"
    cd "$build" || return
    set -x
    env ${setting:+"$setting"} ../source/configure --host="$arch-w64-mingw32" --prefix="$build/install" \
        CC="$tonic cc -target $arch-windows-gnu" CXX="$tonic c++ -target $arch-windows-gnu" LD="$tonic ld.lld -m $emulation" \
        AR="$tonic ar" RANLIB="$tonic ranlib" DLLTOOL="$tonic dlltool" > configure.log 2>&1
    { local configured=$?; } 2> /dev/null
    make > make.log 2>&1
    { local made=$?; } 2> /dev/null
    make install > install.log 2>&1
    { local installed=$?; } 2> /dev/null
    set +x
    {
        echo "== $name: configure $configured, make $made, make install $installed"
        grep -E 'recognize dependent|checking for (objdump|file)\b|nm output|build shared' configure.log
        echo "DLLs: $(cd install 2> /dev/null && ls bin/*.dll 2> /dev/null | tr '\n' ' ')"
        grep -m1 -E 'linker path does not have real file|libtool will only create a static' make.log
        for dll in install/bin/*.dll; do
            [ -f "$dll" ] && echo "$dll imports: $(grep -aoiE '[a-z0-9_-]+\.dll' "$dll" | sort -fu | tr '\n' ' ')"
        done
        if [ -f install/bin/main.exe ]; then ./install/bin/main.exe; echo "program exit $?"; else echo "no program"; fi
    } 2>&1 | tee summary.txt
    cd "$work"
}

echo "nm: $(command -v nm) objdump: $(command -v objdump) file: $(command -v file)"
try default ''
try pass_all lt_cv_deplibs_check_method=pass_all
hidden=
for tool in nm objdump file strip dumpbin link; do
    found=$(command -v "$tool") || continue
    case $found in /usr/bin/*) mv "$found".exe "$found.hidden" 2> /dev/null || mv "$found" "$found.hidden"; hidden="$hidden $tool" ;; esac
done
hash -r
echo "hidden:$hidden; nm: $(command -v nm) objdump: $(command -v objdump) file: $(command -v file)"
try pass_all-no-tools lt_cv_deplibs_check_method=pass_all
sed -i 's/-lws2_32/-lnosuch/' "$work/source/Makefile.in"
try pass_all-misspelled lt_cv_deplibs_check_method=pass_all
grep -h 'nosuch' "$work/pass_all-misspelled/make.log" | tail -3
grep -q '^port 13330, valid 1, invalid 2' "$work/pass_all/summary.txt" && grep -q 'program exit 0' "$work/pass_all/summary.txt" &&
    grep -q 'program exit 0' "$work/pass_all-no-tools/summary.txt" && ! ls "$work"/default/install/bin/*.dll 2> /dev/null
